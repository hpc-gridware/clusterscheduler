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

# package manager to be used for 3rdparty code which has custom rules (*not*
# cmake) none: use hand written code below we might want to use conan or VCPKG
# instead but - none of them has libplpa (which we need to get rid of) - conan
# has libdb and jemalloc - VCPKG only has an old version of libdb (4.8.30)
#
# for cmake projects we use CPM
set(SGE_PACKAGE_MANAGER none)

# The versions of the 3rdparty packages we build ourselves. Each version is installed to a
# directory of its own,
#
#    ${PROJECT_3RDPARTY_HOME}/<package>-<version>[-p<level>]/<arch>/<os>/<os-version>/<build-type>
#
# e.g. ~/3rd_party/jemalloc-5.3.0/lx-amd64/rocky/Linux_release_8.10/Debug, so a build expecting
# another version than the one installed builds and installs that one instead of silently using
# what it finds. A package we patch has a patch level, PROJECT_3RDPARTY_<PACKAGE>_PATCHLEVEL,
# which is part of the directory for the same reason: increment it whenever its patches change.
# The libdb5 repository has no releases or tags, so berkeleydb is built from a commit of its
# master branch. The version is still the one master carries, see DB_VERSION_* in its
# dist/RELEASE.
set(PROJECT_3RDPARTY_BERKELEYDB_VERSION "5.3.28")
set(PROJECT_3RDPARTY_JEMALLOC_VERSION "5.4.0")
set(PROJECT_3RDPARTY_HWLOC_VERSION "2.10.0")

# ankerl::unordered_dense, the hash tables of the list indices of libs/tom (CS-3469): two headers, kept
# unchanged in source/3rdparty/unordered_dense (upstream tag v4.11.0, commit below) with their LICENSE, so
# that every build compiles the same version, also with WITH_OS_3RDPARTY. An update replaces the headers
# and the LICENSE file there, the version and the commit here, and the license text in
# source/dist/3rd_party/3rd_party_licscopyrights.md. The SBOM (cmake/Sbom.cmake) lists it from these.
# sha256 of the headers: unordered_dense.h 5203ebf3549b58f03fdf5f15f76260733b0078aca63899cf92bdac69791e7215,
# stl.h 9c73df6ca10fa117169a6de9c524429fa6e7e1776d589242ce18096d145473c7
set(PROJECT_3RDPARTY_UNORDERED_DENSE_VERSION "4.11.0")
set(PROJECT_3RDPARTY_UNORDERED_DENSE_COMMIT "93dba42748add0675a5c3071c5a12f53fa53b1d6")
set(PROJECT_3RDPARTY_UNORDERED_DENSE_INCLUDE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../source/3rdparty/unordered_dense/include")

# The patches applied to berkeleydb, from source/3rdparty/berkeleydb, as <file>=<CVE it resolves>
# - security fixes the distributions apply to 5.3.28 as well. Oracle no longer fixes 5.x, and the
# later versions are under the AGPL. The SBOM (cmake/Sbom.cmake) lists them with their CVE.
set(PROJECT_3RDPARTY_BERKELEYDB_PATCHES "db-5.3.28-cwd-db_config.patch=CVE-2017-10140")
# taken when this file is included, CMAKE_CURRENT_LIST_DIR is the caller's in a function
set(PROJECT_3RDPARTY_BERKELEYDB_PATCH_DIR "${CMAKE_CURRENT_LIST_DIR}/../source/3rdparty/berkeleydb")
set(PROJECT_3RDPARTY_BERKELEYDB_PATCHLEVEL "1")

# What is fetched from a branch is pinned to a commit by its full hash, and a downloaded tarball
# is verified by its hash - so that every build uses the same code, and the SBOM (cmake/Sbom.cmake)
# can state which one. Update them deliberately, together with the version above.
#
# rapidjson: 1.1.0 is its only release and does not work for us - the operating system
# distributions patch it, master has the fixes. Replace the commit by a release tag once rapidjson
# publishes one. CPM recognises a full hash and skips the shallow clone, which git could not do
# for a commit.
set(PROJECT_3RDPARTY_BERKELEYDB_COMMIT "a13b35e72cd996c304fffdd46a1765f506e5fdd0")
set(PROJECT_3RDPARTY_RAPIDJSON_COMMIT "24b5e7a8b27f42fa16b96fc70aade9106cf7102f")
set(PROJECT_3RDPARTY_HWLOC_SHA256
    "c7fd8a1404a9719c76aadc642864b9f77aed1dc1fc8882d6af861a9260ba240d")

# CPM fetches rapidjson. It is a build tool, not part of the product, and the SBOM lists it as
# one. cmake/CPM.cmake downloads this release and verifies it by the SHA-256 of its CPM.cmake,
# see get_cpm.cmake of the release for the hash.
set(PROJECT_3RDPARTY_CPM_VERSION "0.43.2")
set(PROJECT_3RDPARTY_CPM_SHA256
    "49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa")

# the download directory of hwloc carries major.minor only, e.g. v2.10/hwloc-2.10.0
string(REGEX MATCH "^[0-9]+\\.[0-9]+" hwloc_series ${PROJECT_3RDPARTY_HWLOC_VERSION})
set(PROJECT_3RDPARTY_HWLOC_URL "https://download.open-mpi.org/release/hwloc/v${hwloc_series}")
string(APPEND PROJECT_3RDPARTY_HWLOC_URL "/hwloc-${PROJECT_3RDPARTY_HWLOC_VERSION}.tar.gz")

# PROJECT_3RDPARTY_<PACKAGE>_DIR, the installation directory of each of them
foreach (package BERKELEYDB JEMALLOC HWLOC)
    string(TOLOWER ${package} package_name)
    set(package_version ${PROJECT_3RDPARTY_${package}_VERSION})
    if (DEFINED PROJECT_3RDPARTY_${package}_PATCHLEVEL)
        string(APPEND package_version "-p${PROJECT_3RDPARTY_${package}_PATCHLEVEL}")
    endif ()
    set(PROJECT_3RDPARTY_${package}_DIR
        "${PROJECT_3RDPARTY_HOME}/${package_name}-${package_version}/${PROJECT_3RDPARTY_PLATFORM}")
endforeach ()

# the include directories of the 3rdparty packages we build ourselves, filled by
# build_third_party() - the OS packages install their headers to the default search path
set(PROJECT_3RDPARTY_INCLUDES "")

# @brief add a 3rdparty package to the 3rdparty target unless it is installed already
#
# The 3rdparty target builds and installs what is missing, so it can be run on every build and
# costs nothing when all packages are there. A package counts as installed when both the header
# and the library the build uses exist in its installation directory - the header alone would
# also be found after an installation which broke off before the library was in place.
#
# -DREBUILD_3RDPARTY=ON adds every package regardless. It holds for one configure run only, so
# that it is not carried over into every later reconfigure of the same build directory.
#
# A package which is added has its ExternalProject stamps removed. A build directory which built
# it before still holds them, and with them the target counts as up to date and installs nothing
# - which is what happens when the installation directory was deleted after the package was
# built.
#
# @param name         the package, as it is called in messages
# @param target       the ExternalProject target building and installing it
# @param prefix       the PREFIX of the ExternalProject, its stamps are below it
# @param install_path the installation directory of the package
# @param header       a header the package installs, relative to <install_path>/include
# @param library      the full path of the library the build links
# @return             appends <target> to 3rdparty_list in the caller's scope when it is missing
function(add_third_party_if_missing name target prefix install_path header library)
    if (REBUILD_3RDPARTY)
        message(STATUS "3rdparty ${name} is rebuilt and installed to ${install_path}")
    elseif (NOT EXISTS "${install_path}/include/${header}" OR NOT EXISTS "${library}")
        message(STATUS "3rdparty ${name} is missing, it is built and installed to ${install_path}")
    else ()
        message(STATUS "3rdparty ${name} is installed in ${install_path}")
        return()
    endif ()
    file(REMOVE_RECURSE "${prefix}/src/${target}-stamp")
    list(APPEND 3rdparty_list ${target})
    set(3rdparty_list ${3rdparty_list} PARENT_SCOPE)
endfunction()

function(build_third_party 3rdparty_build_path)
    set(3rdparty_includes "")

    # rapidjson, the only header-only 3rdparty package: either CPM fetches it or
    # the OS provides it, and in both cases RAPIDJSON_INCLUDE_DIR is the single
    # name the include path is built from (CS-2898). The include path used to be
    # CPM_PACKAGE_rapidjson_SOURCE_DIR, which only exists when CPM added the
    # package - so with WITH_OS_3RDPARTY=ON nothing set it and nothing replaced
    # it either, and every target was compiled with -I/include: a path that does
    # not exist and that gcc accepts without a word. Whether the build worked
    # then depended on rapidjson happening to sit in a default search path, and
    # the first clue when it did not was a fatal error in sge_monitor.h, in the
    # middle of compiling rather than at configure time.
    if (WITH_OS_3RDPARTY)
        # The OS package puts its headers into the default search path, so the
        # directory is looked up here only to turn a missing dependency into a
        # configure error instead of a compile error in sge_monitor.h.
        find_path(RAPIDJSON_OS_INCLUDE_DIR NAMES rapidjson/document.h)
        if (NOT RAPIDJSON_OS_INCLUDE_DIR)
            message(FATAL_ERROR "rapidjson headers not found - install rapidjson-devel (RPM) or rapidjson-dev (DEB), or configure with -DWITH_OS_3RDPARTY=OFF to let CPM fetch it")
        endif ()
        message(STATUS "3rdparty rapidjson is installed in ${RAPIDJSON_OS_INCLUDE_DIR}")
        set(RAPIDJSON_INCLUDE_DIR "${RAPIDJSON_OS_INCLUDE_DIR}" PARENT_SCOPE)
    else ()
        include(cmake/CPM.cmake)
        # A commit of master, see PROJECT_3RDPARTY_RAPIDJSON_COMMIT above. Only the headers are
        # needed, so CPM downloads rapidjson without adding it as a subproject: its CMakeLists
        # looks for ccache and, when it finds one, sets the GLOBAL RULE_LAUNCH_COMPILE and
        # RULE_LAUNCH_LINK properties, which put ccache in front of every compile and link of
        # the whole project (an LTO link then broke with an internal compiler error).
        cpmaddpackage(NAME rapidjson
                      GITHUB_REPOSITORY Tencent/rapidjson
                      GIT_TAG ${PROJECT_3RDPARTY_RAPIDJSON_COMMIT}
                      DOWNLOAD_ONLY YES)
        if (NOT IS_DIRECTORY "${CPM_PACKAGE_rapidjson_SOURCE_DIR}/include")
            message(FATAL_ERROR "CPM did not provide the rapidjson sources: ${CPM_PACKAGE_rapidjson_SOURCE_DIR}/include is not a directory")
        endif ()
        set(RAPIDJSON_INCLUDE_DIR "${CPM_PACKAGE_rapidjson_SOURCE_DIR}/include" PARENT_SCOPE)
    endif ()

    set(3rdparty_list "")
    if (${SGE_PACKAGE_MANAGER} STREQUAL none)
        include(ExternalProject)

        # The autoconf builds below take "gcc" from PATH unless they are told which
        # compiler to use, and that is not necessarily the one cmake/Toolchain.cmake
        # selected for the project. On the CentOS 7 build host it is the system gcc
        # 4.8, which cannot compile jemalloc 5.4.0: its os/detect.h uses
        # __has_include, which gcc 4.8 does not know. The libraries are therefore
        # handed the project's compilers, together with the toolchain flags (the -B
        # path of the binutils and the multiarch paths) that such a compiler needs
        # to find its assembler, linker and the system's crt files. Where no
        # toolchain is selected, this is the system compiler cmake found, and the
        # flags are empty.
        # The compilers go into the environment of the configure step, not onto
        # its command line: jemalloc 5.3.0's autogen.sh passes its arguments on
        # as an unquoted $@, which splits "CC=gcc -B..." into words and makes
        # configure reject the -B as an unknown option.
        string(STRIP "${CMAKE_C_COMPILER} ${CMAKE_C_FLAGS_INIT}" 3rdparty_cc)
        string(STRIP "${CMAKE_CXX_COMPILER} ${CMAKE_CXX_FLAGS_INIT}" 3rdparty_cxx)
        set(3rdparty_env ${CMAKE_COMMAND} -E env "CC=${3rdparty_cc}" "CXX=${3rdparty_cxx}")
        message(STATUS "3rdparty compilers: CC=${3rdparty_cc} CXX=${3rdparty_cxx}")

        # berkeleydb
        if (WITH_SPOOL_BERKELEYDB)
            message(STATUS "adding 3rdparty berkeleydb")
            if (WITH_OS_3RDPARTY)
                find_library(berkeleydb_path NAMES ${CMAKE_SHARED_LIBRARY_PREFIX}db${CMAKE_SHARED_LIBRARY_SUFFIX})
                add_library(berkeleydb SHARED IMPORTED GLOBAL)
                set_target_properties(berkeleydb PROPERTIES IMPORTED_LOCATION
                        ${berkeleydb_path})
            else ()
                if(SGE_ARCH STREQUAL "lx-riscv64")
                  set(CUSTOM_CFLAGS "CFLAGS=-Wno-implicit-int -Wno-incompatible-pointer-types")
                endif()
                if(SGE_ARCH STREQUAL "lx-arm64")
                  # BDB's mutex.m4 has no aarch64 case and falls back to
                  # UNIX/fcntl mutexes, which were removed in BDB >= 4.8.
                  # Force POSIX/pthreads mutexes instead.
                  set(CUSTOM_DB_FLAGS "--with-mutex=POSIX/pthreads")
                  # old BDB sources do not compile with modern GCC defaults
                  set(CUSTOM_CFLAGS "CFLAGS=-Wno-implicit-int -Wno-incompatible-pointer-types")
                endif()
                # BDB 5.3 predates C99 being enforced: its configure probes write
                # "main() {" without a return type. GCC 14 and later reject that
                # instead of warning, so every probe fails - including the one for
                # POSIX mutexes, after which configure falls back to FCNTL mutexes
                # and aborts with "Support for FCNTL mutexes was removed in BDB 4.8".
                # Measured: gcc 11 (Ubuntu 22.04) builds it, gcc 15 (Ubuntu 26.04)
                # does not, on the same sources - so this is bound to the compiler,
                # not to SGE_ARCH. Older compilers ignore an unknown -Wno-* option
                # unless they emit another diagnostic anyway, so this stays harmless
                # on the CentOS 6/7/8 toolchains.
                if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND
                   CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 14)
                  set(CUSTOM_CFLAGS "CFLAGS=-Wno-implicit-int -Wno-incompatible-pointer-types -Wno-implicit-function-declaration -Wno-return-type")
                endif()
                set(3rdparty_install_path ${PROJECT_3RDPARTY_BERKELEYDB_DIR})
                # The patch step runs again whenever the build is redone on the same sources, so
                # a patch which is applied already is skipped instead of failing.
                set(bdb_patch_command "cp ${PROJECT_AUTOMAKE_SRC} dist")
                foreach (entry ${PROJECT_3RDPARTY_BERKELEYDB_PATCHES})
                    string(REGEX REPLACE "=.*$" "" patch "${entry}")
                    set(patch_file "${PROJECT_3RDPARTY_BERKELEYDB_PATCH_DIR}/${patch}")
                    string(APPEND bdb_patch_command " && (git apply --check -R ${patch_file}")
                    string(APPEND bdb_patch_command " 2>/dev/null || git apply ${patch_file})")
                endforeach ()
                set(berkeleydb_lib ${CMAKE_SHARED_LIBRARY_PREFIX}db${CMAKE_SHARED_LIBRARY_SUFFIX})
                set(berkeleydb_lib ${3rdparty_install_path}/lib/${berkeleydb_lib})
                add_third_party_if_missing(berkeleydb 3rd_party_berkeleydb
                        ${3rdparty_build_path}/berkeleydb ${3rdparty_install_path}
                        db.h ${berkeleydb_lib})
                list(APPEND 3rdparty_includes ${3rdparty_install_path}/include)
                externalproject_add(
                        3rd_party_berkeleydb
                        EXCLUDE_FROM_ALL TRUE
                        PREFIX ${3rdparty_build_path}/berkeleydb
                        INSTALL_DIR ${3rdparty_install_path}
                        GIT_REPOSITORY https://github.com/Positeral/libdb5.git
                        GIT_TAG ${PROJECT_3RDPARTY_BERKELEYDB_COMMIT}
                        # update config.guess and config.sub with current versions of the installed
                        # automake, and apply our patches
                        PATCH_COMMAND /bin/sh -c "${bdb_patch_command}"
                        CONFIGURE_COMMAND ${3rdparty_env} dist/configure
                           --prefix ${3rdparty_install_path}
                           ${CUSTOM_DB_FLAGS}
                           ${CUSTOM_CFLAGS}
                        BUILD_IN_SOURCE TRUE
                        BUILD_ALWAYS FALSE
                        # -j1 on purpose: make passes its -j down through MAKEFLAGS,
                        # and the testsuite builds this target with -j 128. BDB's
                        # makefile cannot take that - "clean" and "all" then run at
                        # the same time and the link dies with
                        # "mut_tas.lo is not a valid libtool object".
                        BUILD_COMMAND make -j1 clean all
                        INSTALL_COMMAND make install)
                add_library(berkeleydb SHARED IMPORTED GLOBAL)
                set_target_properties(
                        berkeleydb
                        PROPERTIES
                        IMPORTED_LOCATION
                        ${berkeleydb_lib}
                )
            endif ()
        endif ()
        # @todo @todo db_* man pages

        # jemalloc
        if (WITH_JEMALLOC)
            message(STATUS "adding 3rdparty jemalloc")
            if (WITH_OS_3RDPARTY)
                find_library(jemalloc_path NAMES ${CMAKE_STATIC_LIBRARY_PREFIX}jemalloc_pic${CMAKE_STATIC_LIBRARY_SUFFIX})
                add_library(jemalloc STATIC IMPORTED GLOBAL)
                set_target_properties(jemalloc PROPERTIES IMPORTED_LOCATION
                        ${jemalloc_path})
            else ()
                set(3rdparty_install_path ${PROJECT_3RDPARTY_JEMALLOC_DIR})
                set(jemalloc_lib ${CMAKE_STATIC_LIBRARY_PREFIX}jemalloc_pic)
                string(APPEND jemalloc_lib ${CMAKE_STATIC_LIBRARY_SUFFIX})
                set(jemalloc_lib ${3rdparty_install_path}/lib/${jemalloc_lib})
                add_third_party_if_missing(jemalloc 3rd_party_jemalloc
                        ${3rdparty_build_path}/jemalloc ${3rdparty_install_path}
                        jemalloc/jemalloc.h ${jemalloc_lib})
                list(APPEND 3rdparty_includes ${3rdparty_install_path}/include)
                externalproject_add(
                        3rd_party_jemalloc
                        EXCLUDE_FROM_ALL TRUE
                        PREFIX ${3rdparty_build_path}/jemalloc
                        INSTALL_DIR ${3rdparty_install_path}
                        GIT_REPOSITORY https://github.com/jemalloc/jemalloc.git
                        GIT_TAG ${PROJECT_3RDPARTY_JEMALLOC_VERSION}
                        # --disable-cxx works around jemalloc 5.3.0's
                        # src/jemalloc_cpp.cpp failing to build with libstdc++
                        # >= GCC 13 ('__throw_bad_alloc' is not in std::).
                        # Only jemalloc's C interface is used by GCS.
                        CONFIGURE_COMMAND ${3rdparty_env} ./autogen.sh --prefix ${3rdparty_install_path}
                        --disable-shared --disable-initial-exec-tls --disable-cxx
                        BUILD_IN_SOURCE TRUE
                        BUILD_ALWAYS FALSE
                        BUILD_COMMAND make)
                add_library(jemalloc STATIC IMPORTED GLOBAL)
                set_target_properties(
                        jemalloc
                        PROPERTIES
                        IMPORTED_LOCATION
                        ${jemalloc_lib}
                )
            endif ()
        endif ()

        if (WITH_HWLOC)
            message(STATUS "adding 3rdparty hwloc")
            if (WITH_OS_3RDPARTY)
                find_library(hwloc_path NAMES ${CMAKE_SHARED_LIBRARY_PREFIX}hwloc${CMAKE_SHARED_LIBRARY_SUFFIX})
                add_library(hwloc SHARED IMPORTED GLOBAL)
                set_target_properties(hwloc PROPERTIES IMPORTED_LOCATION
                        ${hwloc_path})
            else ()
                # A static libhwloc.a carries no dependency information, so every
                # backend hwloc compiles in has to be resolved by whoever links it.
                # OpenCL stays enabled and is linked via SGE_TOPO_LIB; CUDA and NVML
                # are not, because they cannot be linked on the arm64 build host:
                # libcudart.so lives outside the linker path and libnvidia-ml.so
                # (the unversioned development symlink) does not exist there at all.
                # --disable-pci for the same reason, mirrored: libpciaccess links on
                # the arm64 host but not on the amd64 one, so a shared link list
                # cannot satisfy both.
                # GCS calls no hwloc GPU function anyway - verified: not a single
                # hwloc_opencl/cuda/nvml call under source/.
                set(3rdparty_install_path ${PROJECT_3RDPARTY_HWLOC_DIR})
                set(hwloc_lib ${CMAKE_STATIC_LIBRARY_PREFIX}hwloc${CMAKE_STATIC_LIBRARY_SUFFIX})
                set(hwloc_lib ${3rdparty_install_path}/lib/${hwloc_lib})
                add_third_party_if_missing(hwloc 3rd_party_hwloc
                        ${3rdparty_build_path}/hwloc ${3rdparty_install_path}
                        hwloc.h ${hwloc_lib})
                list(APPEND 3rdparty_includes ${3rdparty_install_path}/include)
                if(SGE_ARCH STREQUAL "osol-amd64")
                  set(CUSTOM_CFLAGS CFLAGS=-Wno-incompatible-pointer-types)
                endif()
                externalproject_add(
                        3rd_party_hwloc
                        EXCLUDE_FROM_ALL TRUE
                        PREFIX ${3rdparty_build_path}/hwloc
                        INSTALL_DIR ${3rdparty_install_path}
                        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
                        CONFIGURE_COMMAND ${3rdparty_env} ./configure
                           --prefix ${3rdparty_install_path}
                           --enable-static --disable-libxml2 --disable-cuda --disable-nvml --disable-rsmi --disable-levelzero --disable-gl --disable-pci
                           ${CUSTOM_CFLAGS}
                        BUILD_IN_SOURCE TRUE
                        BUILD_ALWAYS FALSE
                        BUILD_COMMAND make
                        URL_HASH SHA256=${PROJECT_3RDPARTY_HWLOC_SHA256}
                        # put URL last to avoid the "At least one entry of URL is a path (invalid in a list)"-problem
                        URL ${PROJECT_3RDPARTY_HWLOC_URL})
                add_library(hwloc STATIC IMPORTED GLOBAL)
                set_target_properties(
                        hwloc
                        PROPERTIES
                        IMPORTED_LOCATION
                        ${hwloc_lib}
                )
            endif ()
        endif ()

        if (WITH_OPENSSL)
            # for openssl we rely on the OS packages only
            message(STATUS "checking for openssl")
            set (OPENSSL_INCLUDE_DIR /usr/include)
            if (SGE_ARCH MATCHES "darwin-.*")
                if (EXISTS "/opt/local/include/openssl")
                    # the darwin MacPorts packages install to /opt/local
                    set (OPENSSL_INCLUDE_DIR /opt/local/include)
                endif()
            endif()
            if (SGE_ARCH MATCHES "fbsd-.*")
               if (EXISTS "/usr/local/include/openssl")
                  # the freebsd openssl3 package installs to /usr/local
                  set (OPENSSL_INCLUDE_DIR /usr/local/include)
               endif()
            endif()
            message(STATUS "searching for openssl in ${OPENSSL_INCLUDE_DIR}")

            if (EXISTS "${OPENSSL_INCLUDE_DIR}/openssl" OR EXISTS "${OPENSSL_INCLUDE_DIR}/openssl3")
                # this is the old CSP mode
                #add_compile_definitions("SECURE")
                #add_compile_definitions("LOAD_OPENSSL")
                if (EXISTS "${OPENSSL_INCLUDE_DIR}/openssl3")
                    # e.g., Rocky-8 with openssl-3.x.x installed
                    # add_compile_definitions("OCS_WITH_OPENSSL3_HEADERS")
                    message(STATUS "Found openssl3 header files")
                    include_directories(BEFORE SYSTEM "${OPENSSL_INCLUDE_DIR}/openssl3")
                    add_compile_definitions("OCS_WITH_OPENSSL")
                else()
                    file(STRINGS "${OPENSSL_INCLUDE_DIR}/openssl/opensslv.h" OPENSSL_MAJOR REGEX "^#.*define OPENSSL_VERSION_MAJOR ")
                    string(REGEX REPLACE "#.*define OPENSSL_VERSION_MAJOR +([0-9]+).*" "\\1" OPENSSL_MAJOR "${OPENSSL_MAJOR}")
                    message(STATUS "Found openssl version: ${OPENSSL_MAJOR}")
                    if (NOT OPENSSL_MAJOR EQUAL "3" AND NOT OPENSSL_MAJOR EQUAL "4")
                        # OpenSSL before 3.0 does not define OPENSSL_VERSION_MAJOR
                        if (OPENSSL_MAJOR STREQUAL "")
                            set(OPENSSL_MAJOR "< 3")
                        endif()
                        message(FATAL_ERROR "TLS encryption requires the OpenSSL 3 or 4 "
                                "development files, found OpenSSL ${OPENSSL_MAJOR} in "
                                "${OPENSSL_INCLUDE_DIR}/openssl. "
                                "Install OpenSSL 3 or 4 or build without TLS: -DWITH_OPENSSL=OFF")
                    endif()
                    # e.g., Ubuntu 22.04 and later with openssl-3.x being default
                    # (usr/include/openssl), Ubuntu 26.10 and Fedora 45 with openssl-4.x
                    add_compile_definitions("OCS_WITH_OPENSSL")
                endif()
            else()
                message(FATAL_ERROR "TLS encryption requires the OpenSSL 3 or 4 development files, "
                        "none found in ${OPENSSL_INCLUDE_DIR}. "
                        "Install OpenSSL 3 or 4 or build without TLS: -DWITH_OPENSSL=OFF")
            endif()
        endif()
    endif ()

    # add a target containing the 3rdparty libs which are not installed yet
    message(STATUS "We are building the following 3rdparty libraries: ${3rdparty_list}")
    add_custom_target(3rdparty DEPENDS ${3rdparty_list})
    # one configure run only, see add_third_party_if_missing()
    unset(REBUILD_3RDPARTY CACHE)

    set(PROJECT_3RDPARTY_INCLUDES ${3rdparty_includes} PARENT_SCOPE)
endfunction(build_third_party)

# copy thirdparty files from their installation directory
# to the current build directory
# make sure that they contain the correct rpath
function(install_third_party_bin 3rdparty_install_path target_dir files)
    foreach (file IN LISTS ${files})
        add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${file}
                COMMAND cp ${3rdparty_install_path}/bin/${file} ${CMAKE_CURRENT_BINARY_DIR}
                COMMAND chmod 755 ${CMAKE_CURRENT_BINARY_DIR}/${file}
                COMMAND patchelf --set-rpath ${CMAKE_INSTALL_RPATH} ${CMAKE_CURRENT_BINARY_DIR}/${file}
                VERBATIM
        )
        message(STATUS "adding 3rdparty bin ${file}")
        add_custom_target(${file}
                ALL
                DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${file}
        )
        install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/${file} DESTINATION utilbin/${SGE_ARCH})
    endforeach ()
endfunction()

function(install_third_party_lib 3rdparty_install_path target_dir files)
    foreach (file IN LISTS ${files})
        set(libname "${CMAKE_SHARED_LIBRARY_PREFIX}${file}${CMAKE_SHARED_LIBRARY_SUFFIX}")
        add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${libname}
                # -d keeps the symlinks (libdb-5.so points at libdb-5.3.so), but no -a/-p:
                # since coreutils 9 cp reports a failure to carry the ACLs over from the
                # NFS source as an error, and the build dies. Timestamps are enough here,
                # the mode comes from the source and install(PROGRAMS) sets it again.
                COMMAND cp -d --preserve=timestamps --no-preserve=xattr,context ${3rdparty_install_path}/lib/${libname} ${CMAKE_CURRENT_BINARY_DIR}
                VERBATIM
        )
        message(STATUS "adding 3rdparty lib ${libname}")
        add_custom_target(${libname}
                ALL
                DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${libname}
        )
        install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/${libname} DESTINATION lib/${SGE_ARCH})
    endforeach ()
endfunction()

