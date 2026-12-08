# Prepare a Host as Development Machine

To do development for the xxQS_NAMExx you need a host or virtual machine that provides the following prerequisites. The recommended build platform is CentOS Linux 8.x for the lx-amd64 architecture.

## Software Prerequisites

For the xxQS_NAMExx core product, the environment has to provide:

* cmake >= 3.24 
* git
* to build OCS/GCS 9.0.x or 9.1.x: devtoolset-11 (gcc/g++ >= 11.2 or similar to support C++20) 
* to build OCS/GCS 9.2.x or later: devtoolset-15 (gcc/g++ >= 15.2 or similar to support C++23)
* autoconf
* automake
* patchelf

Depending on the OS, additional packages are required:

* libtirpc-devel (Linux)
* libudev-dev (Linux), libudev-devd (FreeBSD)
* systemd-devel (RPM based distributions) or libsystemd-dev (Debian based distributions) (Linux).
  These packages provide `/usr/include/systemd/sd-bus.h`. The cmake build enables systemd support
  (`WITH_SYSTEMD`) only if this header is found. `libudev-dev` is *not* sufficient, it only ships
  `libudev.h`. Without it, the daemons are built without systemd integration, which means that jobs
  are not started in systemd scopes (no cgroup based core binding, device isolation or accounting).
  The library itself (`libsystemd.so.0`) is loaded at runtime via `dlopen()`, so only the development
  headers are needed at build time.
* some cmake versions delivered with the OS are either too old or too new, and you need to install cmake yourself.
  In such a case we recommend installing version 3.27.9.

Relying on os packages for the 3rdparty tools requires the following additional packages:

* BDB
* hwloc 

Support for TLS encryption is built by default and requires OpenSSL version 3.x or 4.x.
On build hosts the development package is required, on target hosts the runtime package is required when TLS
encryption is used.
Binaries built with the OpenSSL 3 header files use OpenSSL 4 on target hosts where it is installed,
and OpenSSL 3 otherwise. Binaries built with the OpenSSL 4 header files require OpenSSL 4 on the
target hosts.
The cmake build checks for the OpenSSL header files having the correct version and fails if they are missing.
To build without support for TLS encryption, pass `-DWITH_OPENSSL=OFF` to cmake.

Spooling to PostgreSQL is built with `-DWITH_SPOOL_POSTGRES=ON` (off by default) and requires the development
package of the PostgreSQL client library (libpq) on build hosts; the qmaster host needs the libpq runtime library
when PostgreSQL spooling is used. The package names are given in the sections below where they are known.

Documentation is written in Markdown. To be able to generate product man pages and PDF manuals, you need:

* pandoc
* texlive
* texlive-xetex

Source code documentation can be extracted via:

* Doxygen
* graphviz, ... (Dependencies depend also on the platform)

To test your changes, you need to be able to run the automated testsuite which requires:

* TCL >= 8.5 
* Expect >= 5.45
* vim

Certain tests of the automated test environment require:

* xterm 
* mailx
* perl 
* python3
* xmllint (from libxml2), for the checks of the XML output of the clients against the XML schemas
* ajv (JSON Schema validator) with ajv-formats, for the checks of the JSON output against the JSON schemas
* ...

The package names of xmllint are listed per platform below; on macOS it is part of the system.
ajv is installed with npm (Node.js) on the master host of the test cluster, where the JSON checks run it:

```
npm install -g ajv-cli ajv-formats
```

Building the optional Python binding (the `bridge` module consumed by
`gcs-python-api` and `gcs-qmon`) has its own prerequisites — a Python 3 interpreter
with development headers and pybind11, optionally for several Python versions on one
build host. See the chapter *Python Bindings and Build-Host Setup*.

An IDE (e.g., Clion) is optional but might have addition prerequisites (e.g., rsync to support remote compilation). 

If you want to use *CLion* as development environment on Linux or macOS and remote compile for FreeBSD, then
you need to downgrade the `cmake` version to *3.27.9* on FreeBSD. The default `cmake` package provides *3.28.1*
which suites a manual build but is not supported by the *CLion IDE 2023.3.2*.

### CentOS 7 (default for ulx-amd64)

```
yum install -y centos-release-scl
yum install -y devtoolset-11 git autoconf automake flex bison patchelf
yum install -y numactl-devel ncurses-devel libXpm-devel pam-devel pciutils-devel systemd-devel
yum install -y epel-release
yum install -y tcsh expect libxml2
yum install -y libdb libdb-devel hwloc hwloc-devel
yum install -y postgresql-devel
```
#### for repository drmaa-java

Need Java >= 1.8 and Maven.   
Maven (`mvn`) is not in `PATH` by default, source `/opt/rh/rh-maven35/enable`.
```
yum install -y java-1.8.0-openjdk java-1.8.0-openjdk-devel rh-maven35
```

### Debian 12

```
apt-get install -y binutils cmake autoconf automake libudev-dev libsystemd-dev
apt-get install -y build-essential manpages-dev git
apt-get install -y doxygen graphviz
apt-get install -y expect tcl tdom tcllib gnuplot vim libxml2-utils
apt-get install -y tcsh xterm expect gnuplot
apt-get install -y libssl-dev
apt-get install -y libpq-dev
```

#### for repository drmaa-java
```
apt-get install y openjdk-17-jdk maven
```

### Debian 13

```
apt-get install -y git binutils autoconf automake gettext build-essential manpages-dev patchelf 
apt-get install -y expect tcl tdom tcllib gnuplot xterm libxml2-utils
apt-get install -y doxygen graphviz pandoc 
apt-get install -y rapidjson-dev libdb5.3 libdb5.3-dev
apt-get install -y libjemalloc2 libjemalloc-dev hwloc libhwloc-dev
apt-get install -y libudev-dev libmunge-dev libtirpc-dev libsystemd-dev
apt-get install -y libpq-dev
apt-get install -y pandoc texlive*
apt-get install -y libssl-dev
```

#### for repository drmaa-java
```
apt-get install -y openjdk-21-jdk maven
```

### FreeBSD 13/14

```
pkg install cmake git autoconf automake gettext bash libudev-devd
pkg install expect xterm gnuplot vim mailx tcllib libxml2
pkg install hs-pandoc texlive-full tex-xetex munge
pkg install postgresql17-client
```

#### for repository drmaa-java
```
pkg install openjdk8 maven
```

#### for building support of TLS encryption

On FreeBSD 13:      

For TLS encryption support, OpenSSL version 3.x is required.
The openssl 3 development package of FreeBSD seems to be incomplete, it is missing the libcrypto shared library.
Building OpenSSL 3.x from source solved this issue.
The default build (./Configure, make, make install) will install OpenSSL 3.x in /usr/local
where it is found by the cmake build system.

On FreeBSD 14 install with:
```
pkg install openssl
```

### maxOS 14/15 (default for darwin-amd64)

Please note that information here might be outdated because macOS is no default build platform anymore. 
If you need this configuration then please contact sales or support at hpc-gridware.com.

MacPorts is required to install the packages.


```
XCode
XCode command line tools
set SDKROOT to the SDK path that should be used (usually do `export SDKROOT=$(xcrun --sdk macosx --show-sdk-path)`)
XQuartz (for some testsuite tests)
port install cmake git autoconf automake gettext 
port install munge openssl3 
port install expect tcl-tk gnuplot perl
port install pandoc texlive
port install doxygen graphviz
```

### macOS 14 

Homebrew is required to install the packages but munge is not available in Homebrew.

```
XCodeUpdate 
XQuartz (for some testsuite tests)
brew install cmake git autoconf automake gettext
brew install expect tcl-tk gnuplot perl
brew install pandoc texlive
brew install doxygen graphviz
```

@todo development package for OpenSSL

#### for repository drmaa-java
```
```

### openEuler 24.03 LTS (default for lx-loong64)

The repository configuration that ships in the image has to be replaced first. It
enables `OS`, `everything`, `update`, `EPOL`, `debuginfo` and `source`, but for
`loongarch64` the base release publishes **only** `OS` - every other repository answers
with 404 and `dnf` then refuses to do anything at all. The service packs do carry the
full set, at an unchanged glibc 2.38 (only the release number moves on), so point the
configuration at one of those:

```
mkdir -p /etc/yum.repos.d/disabled
mv /etc/yum.repos.d/*.repo /etc/yum.repos.d/disabled/
cat > /etc/yum.repos.d/openEuler-SP4.repo <<EOF
[OS]
name=openEuler-24.03-LTS-SP4 OS
baseurl=https://repo.openeuler.org/openEuler-24.03-LTS-SP4/OS/\$basearch/
enabled=1
gpgcheck=0

[everything]
name=openEuler-24.03-LTS-SP4 everything
baseurl=https://repo.openeuler.org/openEuler-24.03-LTS-SP4/everything/\$basearch/
enabled=1
gpgcheck=0
EOF
dnf clean all && dnf makecache
```

```
dnf install -y --setopt=strict=0 automake autoconf cmake git patchelf
dnf install -y --setopt=strict=0 gcc gcc-c++ make binutils
dnf install -y --setopt=strict=0 systemd-devel libtirpc-devel openssl-devel
dnf install -y --setopt=strict=0 munge-devel hwloc-devel
dnf install -y --setopt=strict=0 libpq-devel
dnf install -y --setopt=strict=0 expect tcl tcllib xterm perl-Env tcsh vim-enhanced libxml2
dnf install -y --setopt=strict=0 doxygen graphviz
```

Use `--setopt=strict=0`: a single unavailable package name otherwise aborts the whole
transaction and nothing is installed at all. Two names differ from the Debian lists -
`vim` is `vim-enhanced` here, and `gnuplot` is not available for `loongarch64`.

`libcurl-devel` is only needed when building with `WITH_CURL=ON`; with the default the
build does not touch libcurl at all (CS-2664).

#### for repository drmaa-java
```
dnf install -y java-1.8.0-openjdk java-1.8.0-openjdk-devel maven
```

### Raspian 11

```
apt-get install git autoconf automake gcc g++ patchelf libntirpc-dev libudev-dev
apt-get install expect xterm gnuplot tdom libxml2-utils
```

`cmake` needs to be (compiled and) installed manually because the default `cmake` package just provides version 3.18.

#### for repository drmaa-java
```
apt-get install -y openjdk-8-jdk maven
```

### Rocky / Alma / Oracle Linux / CentOS - 8 (default for lx-amd64, lx-arm64, lx-ppc64le)
and only for lx-amd64

```
dnf install -y automake autoconf cmake git libtirpc-devel systemd-devel patchelf munge
dnf install -y gcc-toolset-15 gcc-toolset-15-libasan-devel gcc-toolset-15-libubsan-devel
dnf install -y expect tcl tcllib gnuplot xterm libcgroup-tools perl-Env tcsh libxml2
dnf config-manager --set-enabled powertools
dnf --enablerepo=devel install -y doxygen graphviz pandoc
dnf install -y texlive*
dnf install -y openssl3-devel
dnf install -y libpq-devel
```

Depending on the OS patchlevel `cmake` needs to be (compiled and) installed manually because the default `cmake` package might just provide versions < 3.24

#### for repository drmaa-java
```
dnf install -y java-1.8.0-openjdk java-1.8.0-openjdk-devel maven
```

### Rocky / Alma / Oracle Linux / CentOS / RHEL - 9 and 10 

```
dnf install -y automake autoconf cmake git systemd-devel
dnf install -y gcc-toolset-15 gcc-toolset-15-libasan-devel gcc-toolset-15-libubsan-devel munge
dnf install -y expect tcl xterm perl-Env tcsh graphviz libxml2
dnf install epel-release    (or on RHEL 10: dnf install https://dl.fedoraproject.org/pub/epel/epel-release-latest-9.noarch.rpm)
dnf install -y pandoc 
dnf install -y texlive*
dnf install -y openssl-devel
dnf install -y libpq-devel
```

### Solaris 11 (default for sol-amd64)

```
pkg install pkg:/developer/build/automake
pkg install pkg:/developer/build/autoconf 
pkg install pkg:/developer/build/cmake 
pkg install pkg:/developer/gcc                  ;# installs default gcc, currently version 14.2.0
pkg install pkg:/developer/versioning/git
pkg install pkg:/developer/debug/gdb
pkg install pkg:/terminal/xterm
pkg install pkg:/library/security/openssl
pkg install pkg:/shell/expect
pkg install pkg:/library/libxml2
pkg install pkg:/developer/documentation-tool/doxygen
pkg install pkg:/image/graphviz
pkg install pkg:/image/gnuplot
```

#### for repository drmaa-java
```
pkg install pkg:/developer/java/jdk-8
```
Current Solaris 11.4 SRUs deliver OpenSSL 3 as the default. On older SRUs, install `pkg:/library/security/openssl-3`
and set the `openssl` mediator to version 3 (`pkg set-mediator -V 3 openssl`), or build without support for TLS
encryption (`-DWITH_OPENSSL=OFF`).

There is no Maven package in the Solaris 11 package manager,
so you need to install it [manually](https://maven.apache.org/install.html).


### OpenIndiana, OmniOS, ... (default for osol-amd64)

```
pkg install pkg:/developer/build/automake
pkg install pkg:/developer/build/autoconf
pkg install pkg:/developer/gcc-14
pkg install pkg:/developer/versioning/git
pkg install pkg:/developer/debug/gdb
pkg install pkg:/developer/build/cmake
pkg install pkg:/developer/build/gnu-make
pkg install pkg:/terminal/xterm
pkg install pkg:/shell/expect
pkg install pkg:/library/libxml2
pkg install pkg:/developer/documentation-tool/doxygen
pkg install pkg:/image/graphviz
pkg install pkg:/image/gnuplot
```

#### for repository drmaa-java
```
pkg install pkg:/developer/java/openjdk8
pkg install pkg:/developer/build/maven
```

### SUSE Tumbleweed

Used on the single board machine that verifies `lx-riscv64` binaries on real
hardware. It is not the build host for that architecture: it ships gcc 15 and a
correspondingly new `libstdc++`, so binaries produced there require a newer
runtime than most riscv64 targets provide. Build on Ubuntu 24.04 instead.

```
zypper install -y --type pattern devel_C_C++
zypper install -y gdb cmake git patchelf 
zypper install -y openssl libtirpc-devel systemd-devel
zypper install -y doxygen graphviz
zypper install -y tcl expect vim xterm mailx perl gnuplot libxml2-tools
zypper install -y texlive pandoc
zypper install -y libopenssl-devel
```

#### for repository drmaa-java
```
zypper install -y java-1_8_0-openjdk java-1_8_0-openjdk-devel maven
```

### Ubuntu 20/22/24/26 (default for lx-riscv64)

```
apt-get install -y git autoconf automake build-essential manpages-dev patchelf 
apt-get install -y expect tcl tdom tcllib gnuplot xterm libxml2-utils
apt-get install -y doxygen graphviz pandoc 
apt-get install -y rapidjson-dev libdb5.3 libdb5.3-dev
apt-get install -y libjemalloc2 libjemalloc-dev hwloc libhwloc-dev ocl-icd-opencl-dev
apt-get install -y libudev-dev libmunge-dev libtirpc-dev libsystemd-dev
apt-get install -y libpq-dev
apt-get install -y pandoc texlive*
```

#### for building support of TLS encryption

OpenSSL version 3.x is available in Ubuntu 22.04 up to 26.04. Ubuntu 26.10 and later come with
OpenSSL version 4.x.
OpenSSL 3 or 4 is *not* available from OS packages in versions before 22.04.

```
apt-get install -y libssl-dev
```

#### for repository drmaa-java
```
apt-get install -y openjdk-8-jdk maven
```

## Clone the Required Repositories

Create a directory that will hold all git repositories for xxQS_NAMExx. Within this document this directory is referred 
to as *$OCS_BASE*. 

```
cd $OCS_BASE
git clone https://github.com/hpc-gridware/clusterscheduler
git clone https://github.com/hpc-gridware/testsuite
```

If you want to build with closed source extensions then additionally clone

```
git clone https://github.com/hpc-gridware/gcs-extensions
git clone https://github.com/hpc-gridware/gcs-testsuite
```

[//]: # (Each file has to end with two empty lines)

