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

function(architecture_specific_settings)
   get_os_release_info(OS_ID OS_VERSION OS_CODENAME)
   set(OS_ID ${OS_ID} PARENT_SCOPE)
   set(OS_VERSION ${OS_VERSION} PARENT_SCOPE)
   set(OS_CODENAME ${OS_CODENAME} PARENT_SCOPE)

   message(STATUS "Build for Version: ${CMAKE_BUILD_ID}")

   message(STATUS "We are on OS: ${OS_ID}; ${OS_VERSION}; ${OS_CODENAME}")

   # Find the OCS source directory
   # If we build from an umbrella CMakefile we have to add the clusterscheduler sub-dir
   message(STATUS "CMAKE_SOURCE_DIR: ${CMAKE_SOURCE_DIR}")
   get_filename_component(_last_dir "${CMAKE_SOURCE_DIR}" NAME)
   if(_last_dir STREQUAL "clusterscheduler")
      set(OCS_SOURCE_DIR "${CMAKE_SOURCE_DIR}")
   else()
      set(OCS_SOURCE_DIR "${CMAKE_SOURCE_DIR}/clusterscheduler")
   endif()

   # Find the OCS architecture string
   execute_process(COMMAND ${OCS_SOURCE_DIR}/source/dist/util/arch OUTPUT_VARIABLE SGE_ARCH_RAW)
   string(STRIP ${SGE_ARCH_RAW} SGE_ARCH)
   set(SGE_ARCH ${SGE_ARCH} PARENT_SCOPE)
   message(STATUS "Architecture: ${SGE_ARCH}")

   # Find build and compile architecture and target bits
   set(SGE_COMPILE_ARCH_SCRIPT ${OCS_SOURCE_DIR}/source/scripts/compilearch)
   execute_process(COMMAND ${SGE_COMPILE_ARCH_SCRIPT} -b ${SGE_ARCH} OUTPUT_VARIABLE SGE_BUILDARCH_RAW)
   execute_process(COMMAND ${SGE_COMPILE_ARCH_SCRIPT} -c ${SGE_ARCH} OUTPUT_VARIABLE SGE_COMPILEARCH_RAW)
   execute_process(COMMAND ${SGE_COMPILE_ARCH_SCRIPT} -t ${SGE_ARCH} OUTPUT_VARIABLE SGE_TARGETBITS_RAW)
   string(STRIP ${SGE_BUILDARCH_RAW} SGE_BUILDARCH)
   string(STRIP ${SGE_COMPILEARCH_RAW} SGE_COMPILEARCH)
   string(STRIP ${SGE_TARGETBITS_RAW} SGE_TARGETBITS)
   message(STATUS "Buildarch: ${SGE_BUILDARCH}")
   message(STATUS "Compilearch: ${SGE_COMPILEARCH}")
   message(STATUS "Targetbits: ${SGE_TARGETBITS}")

   # the platform part of the directories the 3rdparty tools are installed to once, below
   # ${PROJECT_3RDPARTY_HOME}/<package>-<version> - see BuildThirdParty.cmake
   # this allows us to delete the build directory without having to re-build all 3rdparty tools
   set(PROJECT_3RDPARTY_PLATFORM "${SGE_ARCH}/${OS_ID}/${OS_VERSION}/${CMAKE_BUILD_TYPE}")

   # spaces in file/directory names break the build
   string(REPLACE " " "_" PROJECT_3RDPARTY_PLATFORM ${PROJECT_3RDPARTY_PLATFORM})
   set(PROJECT_3RDPARTY_PLATFORM ${PROJECT_3RDPARTY_PLATFORM} PARENT_SCOPE)
   set(PROJECT_AUTOMAKE_SRC "/usr/share/automake-*/config.*" PARENT_SCOPE)

   # defines for all architectures
   # CMAKE_BUILD_ID is not among them: it changes with every testsuite build and would recompile every source
   # file; only sge_feature.cc prints it and gets it through the generated ocs_build_id.h (CS-3072)
   add_compile_definitions(SGE_ARCH_STRING="${SGE_ARCH}" ${SGE_BUILDARCH} ${SGE_COMPILEARCH} ${SGE_TARGETBITS} COMPILE_DC)

   # defines if extensions are enabled
   if (PROJECT_FEATURES MATCHES "gcs-extensions")
      add_compile_definitions(WITH_EXTENSIONS=1)
      message("Build with extensions is enabled")
   endif()

   if (SGE_ARCH MATCHES "lx-.*" OR SGE_ARCH MATCHES "ulx-.*" OR SGE_ARCH MATCHES "xlx-.*")
      # master is not supported on CentOS 6. Execd is deprecated and will be removed in the future.
      if (SGE_ARCH STREQUAL "xlx-.*")
         set(INSTALL_SGE_BIN_MASTER OFF CACHE BOOL "Install master daemon binaries" FORCE)
         #set(INSTALL_SGE_BIN_EXEC OFF CACHE BOOL "Install execution daemon binaries" FORCE)
      endif()

      # Disable Python for unsupported qmaster architectures
      if (WITH_PYTHON)
         if (SGE_ARCH MATCHES "lx-ppc64le" OR SGE_ARCH MATCHES "lx-s390x")
            set(WITH_PYTHON OFF PARENT_SCOPE)
         endif()
      endif()

      # Linux supported/unsupported amd64
      message(STATUS "We are on Linux: ${SGE_ARCH}")
      # As compile options, not in CMAKE_<LANG>_FLAGS: add_compile_options() sets a directory
      # property, which reaches the caller of this function, and it leaves the flags of the
      # tool chain file (CMAKE_<LANG>_FLAGS_INIT) alone (CS-2657). Appended to the cached
      # CMAKE_<LANG>_FLAGS instead, every cmake run added them once more, the flags of every
      # target changed, and every run rebuilt everything.
      #
      # CS-2897: -Wmissing-include-dirs is not part of -Wall. Without it a -I
      # pointing at a directory that does not exist is accepted without a word,
      # and a header is then taken from wherever else it may be found - which is
      # how 567 dead include paths and the extension override of CS-2896 stayed
      # invisible for two years. With -Werror the next one is a build failure.
      add_compile_options(-Wall -Werror -pedantic -Wmissing-include-dirs)

      # @todo does -fPIC have any disadvantages when not required (only for shared libs)?
      add_compile_options(-fPIC)
      if (CMAKE_BUILD_TYPE STREQUAL "Debug")
         message(STATUS "Doing a debug build")
         # cmake already adds -g, completely disable optimization
         # @todo do we want to add a define like SGE_DEVELOPMENT_BUILD?
         add_compile_options(-O0)
      else ()
         message(STATUS "Doing a release build")
         # cmake already adds -O3 and sets define NDEBUG add_compile_options(-O3)
         if (ENABLE_LTO)
            # CS-2894: link time optimization needs -flto on BOTH sides. At
            # compile time it makes gcc write its intermediate representation
            # into the object files; at link time that is what reads it back.
            # With the link option alone the objects carry no bytecode, the LTO
            # phase finds nothing to do and the link silently stays an ordinary
            # one - which is what this build did from 2023-12-28 until CS-2894.
            #
            # CS-2987: objects that hold only bytecode can be archived only by
            # an ar that loads the compiler's LTO plugin. Hand-written -flto
            # flags left the static libraries to CMAKE_AR, i.e. whatever ar came
            # first in the PATH: the system ar of the EL8 build hosts has no
            # plugin and the link failed, an ar from a gcc-toolset happened to
            # work. CMake's own IPO support sets the LTO flags for compiling and
            # linking and archives with the compiler's wrappers (gcc-ar,
            # gcc-ranlib), which pass the plugin of exactly that compiler.
            # The variable has to reach the caller of this function, because
            # it seeds the INTERPROCEDURAL_OPTIMIZATION property of every
            # target created afterwards. A tool chain without IPO support
            # builds without LTO instead of failing at link time.
            include(CheckIPOSupported)
            check_ipo_supported(RESULT _gcs_ipo OUTPUT _gcs_ipo_output LANGUAGES C CXX)
            if (_gcs_ipo)
               set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON PARENT_SCOPE)
               # Every LTO link runs its own ltrans jobs. CMake passes -flto=auto, which starts
               # as many of them as the host has cores, because the Makefile generator runs the
               # link outside make's jobserver. Under make -j <cores> the links at the end of a
               # build then start up to cores x cores lto1 processes (390 on a 48-core build
               # host, load 564). A small fixed number per link keeps the link phase close to
               # the jobs make already runs. CMake uses the same flags for compiling, where the
               # number has no effect.
               foreach (_gcs_lang C CXX)
                  string(REPLACE "-flto=auto" "-flto=4" _gcs_ipo_options "${CMAKE_${_gcs_lang}_COMPILE_OPTIONS_IPO}")
                  set(CMAKE_${_gcs_lang}_COMPILE_OPTIONS_IPO "${_gcs_ipo_options}" PARENT_SCOPE)
               endforeach ()
               message(STATUS "Link time optimization: on (CMake IPO, at most 4 ltrans jobs per link)")
            else ()
               message(WARNING "ENABLE_LTO is on, but the tool chain does not support link time optimization; building without it: ${_gcs_ipo_output}")
            endif ()
         endif ()
      endif ()
      add_compile_definitions(LINUX _GNU_SOURCE GETHOSTBYNAME_R6 GETHOSTBYADDR_R8
            HAS_IN_PORT_T SPOOLING_dynamic __SGE_COMPILE_WITH_GETTEXT__)
      add_compile_options(-pthread)
      add_link_options(-pthread -rdynamic)

      set(WITH_MTMALLOC OFF PARENT_SCOPE)

      # specific linux architectures
      if (SGE_TARGETBITS STREQUAL "TARGET_32BIT")
         add_compile_definitions(_FILE_OFFSET_BITS=64)
      endif ()

      # Sanitizers
      # -fsanitize=leak - need to disable custom memory allocators
      # -fsanitize=undefined
      # -fsanitize=address
      if (ENABLE_SANITIZERS AND CMAKE_BUILD_TYPE STREQUAL "Debug")
         message(STATUS "Enabling sanitizers")
         set(WITH_JEMALLOC OFF PARENT_SCOPE)
         add_compile_options("-fno-omit-frame-pointer")
         add_link_options("-fno-omit-frame-pointer")
         add_compile_options("-fsanitize=leak")
         add_link_options("-fsanitize=leak")
         add_compile_options("-fsanitize=undefined")
         add_link_options("-fsanitize=undefined")
         add_compile_options("-fsanitize=address")
         add_link_options("-fsanitize=address")
      endif ()

      # Thread sanitizer (CS-2639)
      # Separate from the block above because -fsanitize=thread cannot be combined
      # with -fsanitize=address or -fsanitize=leak; CMakeLists.txt rejects the
      # combination. Like the sanitizers above it needs jemalloc disabled, because
      # TSAN can only see the synchronisation it intercepts in the allocator.
      # A Debug build is required as well: with -O3 the reported stacks are
      # unusable, and TSAN needs the frame pointers kept below.
      if (ENABLE_TSAN AND CMAKE_BUILD_TYPE STREQUAL "Debug")
         message(STATUS "Enabling thread sanitizer")
         set(WITH_JEMALLOC OFF PARENT_SCOPE)
         add_compile_options("-fno-omit-frame-pointer")
         add_link_options("-fno-omit-frame-pointer")
         add_compile_options("-fsanitize=thread")
         add_link_options("-fsanitize=thread")
      elseif (ENABLE_TSAN)
         message(FATAL_ERROR "ENABLE_TSAN requires -DCMAKE_BUILD_TYPE=Debug.")
      endif ()

      # build with systemd?
      # @todo we might want to check the api version, we need at least
      #       - 235: here FreezeUnit and ThawUnit were added (not required, we work around this not being available)
      #       - 231: 240? here sd_bus_process() was added (not required, we work around this)
      #       - 221: here StopUnit was added
      #       Our build hosts are OK as it is (RHEL-8 compatible for lx-* has a recent enough version,
      #       RHEL-7 compatible for ulx-* does not have it at all)
      # Note: WITH_SYSTEMD must be set both in the cache (so it is shown correctly in cmake GUIs and
      #       stays consistent over re-configure runs) and in the parent scope (where it is evaluated).
      #       PARENT_SCOPE and CACHE cannot be combined in a single set() call - doing so silently
      #       stores the literal list "ON;PARENT_SCOPE" in the cache instead.
      if (EXISTS /usr/include/systemd/sd-bus.h)
         set(WITH_SYSTEMD ON CACHE BOOL "Enable systemd support" FORCE)
         set(WITH_SYSTEMD ON PARENT_SCOPE)
         message(STATUS "systemd development files found - building with systemd support")
      else()
         # Reset a possibly stale value, e.g. when the systemd development files have been removed
         # after an earlier configure run.
         set(WITH_SYSTEMD OFF CACHE BOOL "Enable systemd support" FORCE)
         set(WITH_SYSTEMD OFF PARENT_SCOPE)
         message(STATUS "systemd development files (systemd-devel/libsystemd-dev) not found - building without systemd support")
      endif()

      if (SGE_ARCH MATCHES "lx-riscv64")
         # Linux RiscV
         add_compile_options(-fPIC)

         # jemalloc is built with --disable-initial-exec-tls (see OGE-53), so its TLS is reached
         # via __tls_get_addr. The RISC-V linker does not relax that in the executable as on x86.
         # When NSS dlopen()s a module with TLS (e.g. libnss_sss), the next access runs
         # _dl_update_slotinfo -> free() -> jemalloc -> __tls_get_addr ... until the stack overflows.
         # Earlier jemalloc issues on RiscV: CS-162
         set(WITH_JEMALLOC OFF PARENT_SCOPE)
      endif()

      if (SGE_ARCH MATCHES "lx-loong64")
         # Linux LoongArch, New World (upstream ABI, glibc 2.36 and newer).
         # The Old World of Loongnix/Kylin/UOS is a different ABI and would use
         # its own architecture string, see CS-2649.
         add_compile_options(-fPIC)
      endif()

      if (SGE_ARCH STREQUAL "xlx-amd64")
         # can't build jemalloc on CentOS 6 - autoconf is too old
         set(WITH_JEMALLOC OFF PARENT_SCOPE)
         # no Python 3 interpreter of the build runs on glibc 2.12
         set(WITH_PYTHON OFF PARENT_SCOPE)
         add_compile_definitions(XLINUXAMD64)

         # CentOS 6 has this not integrated into libc
         add_link_options(-lrt)
      endif()

      set(JNI_ARCH "linux" PARENT_SCOPE)
   elseif (SGE_ARCH MATCHES "fbsd-amd64")
      # Disable Python for unsupported qmaster architectures
      set(WITH_PYTHON OFF PARENT_SCOPE)

      # FreeBSD
      message(STATUS "We are on FreeBSD: ${SGE_ARCH}")
      set(PROJECT_AUTOMAKE_SRC "/usr/local/share/automake-*/config.*" PARENT_SCOPE)
      # see the Linux branch above
      add_compile_options(-Wall -Werror -pedantic -Wmissing-include-dirs)
      add_compile_definitions(FREEBSD GETHOSTBYNAME GETHOSTBYADDR_M SPOOLING_classic)
      add_compile_options(-fPIC)
      add_link_options(-lpthread -lutil)

      set(WITH_JEMALLOC OFF PARENT_SCOPE)
      set(WITH_SPOOL_BERKELEYDB OFF PARENT_SCOPE)
      set(WITH_SPOOL_DYNAMIC OFF PARENT_SCOPE)

      set(JNI_ARCH "freebsd" PARENT_SCOPE)
      if (WITH_MUNGE)
         # the munge package installs to /usr/local
         include_directories(/usr/local/include)
         link_directories(/usr/local/lib)
      endif()
   elseif (SGE_ARCH MATCHES "sol-.*")
      # Solaris (unsupported for qmaster)

      message(STATUS "We are on Solaris: ${SGE_ARCH}")
      add_compile_definitions(__EXTENSIONS__)
      add_compile_definitions(SOLARIS GETHOSTBYNAME_R5 GETHOSTBYADDR_R7 SPOOLING_dynamic __SGE_COMPILE_WITH_GETTEXT__)
      add_compile_options(-fPIC)
      set(WITH_JEMALLOC OFF PARENT_SCOPE)
      set(WITH_SPOOL_BERKELEYDB OFF PARENT_SCOPE)
      # spooling is for the qmaster, which is not supported here - and there is no PostgreSQL
      # client (libpq and its headers) for Solaris and OpenIndiana in the lab to build it with
      set(WITH_SPOOL_POSTGRES OFF PARENT_SCOPE)
      set(WITH_MUNGE OFF PARENT_SCOPE)
      set(WITH_PYTHON OFF PARENT_SCOPE)

      set(JNI_ARCH "solaris" PARENT_SCOPE)
      if (SGE_ARCH STREQUAL "osol-amd64")
         set(NSL_LIB socket nsl PARENT_SCOPE)
      endif()
   elseif (SGE_ARCH MATCHES "darwin-arm64")
      set(INSTALL_SGE_BIN_EXEC OFF CACHE BOOL "Install execution daemon binaries" FORCE)
      set(INSTALL_SGE_BIN_MASTER OFF CACHE BOOL "Install execution daemon binaries" FORCE)

      # Disable Python for unsupported qmaster architectures
      set(WITH_PYTHON OFF PARENT_SCOPE)

      # Darwin M1/M2/M2Max/M2Pro (arm64) platform
      message(STATUS "We are on macOS: ${SGE_ARCH}")
      # -Wextra
      # see the Linux branch above
      add_compile_options(-Wall -Werror -pedantic -Wmissing-include-dirs)
      set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build architectures for Mac OS X" FORCE)
      add_compile_definitions(DARWIN DARWIN10 GETHOSTBYNAME GETHOSTBYADDR_M SPOOLING_classic)

      # set(WITH_HWLOC OFF PARENT_SCOPE)
      set(WITH_JEMALLOC OFF PARENT_SCOPE)
      set(WITH_SPOOL_BERKELEYDB OFF PARENT_SCOPE)
      set(WITH_SPOOL_DYNAMIC OFF PARENT_SCOPE)

      set(JNI_ARCH "darwin" PARENT_SCOPE)
      if (WITH_MUNGE)
         # for macOS we need to use the MacPorts munge package
         include_directories(/opt/local/var/macports/software/munge/munge-0.5.14_2.darwin_24.arm64/opt/local/include)
         link_directories(/usr/local/lib)
      endif()
      if (WITH_OPENSSL)
         include_directories(/opt/local/libexec/openssl3/include)
      endif()
   else ()
      # unknown platform
      message(WARNING "no arch specific compiler options for ${SGE_ARCH}")
   endif ()
endfunction(architecture_specific_settings)
