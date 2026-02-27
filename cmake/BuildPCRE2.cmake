# Build the PCRE2 library from source
#
# This will add a 'pcre2' target to CMake which will generate the libpcre2-8.a
# static library and the pcre2.h header. If your target requires PCRE2 you
# need to add a dependeny on the 'pcre2' target by adding add_dependencies(<target> pcre2)
# to the CMakeLists.txt. You don't need to link against the pcre2 library
# because the static symbols will be in MaxScale.

set(PCRE2_REPO "https://github.com/PCRE2Project/pcre2.git" CACHE STRING "PCRE2 Git repository")

set(PCRE2_TAG "pcre2-10.42" CACHE STRING "PCRE2 Git tag")
set(PCRE2_VERSION "10.42")

message(STATUS "Using pcre2 version ${PCRE2_VERSION}")

set(PCRE2_BASE "${CMAKE_BINARY_DIR}/pcre2")

set(PCRE2_SOURCE "${PCRE2_BASE}/src")
set(PCRE2_BINARY "${PCRE2_BASE}/build")

ExternalProject_Add(pcre2
  URL "https://mirrors.aliyun.com/debian/pool/main/p/pcre2/pcre2_10.42.orig.tar.gz"
  URL_HASH SHA256=c33b418e3b936ee3153de2c61cc638e7e4fe3156022a5c77d0711bcbb9d64f1f
  DOWNLOAD_NAME "pcre2_10.42.orig.tar.gz"
  SOURCE_DIR ${PCRE2_SOURCE}
  CMAKE_ARGS -DCMAKE_C_FLAGS=-fPIC -DBUILD_SHARED_LIBS=N -DPCRE2_BUILD_PCRE2GREP=N  -DPCRE2_BUILD_TESTS=N -DPCRE2_SUPPORT_JIT=Y
  BINARY_DIR ${PCRE2_BINARY}
  BUILD_COMMAND make
  INSTALL_COMMAND ""
  UPDATE_COMMAND ""
  LOG_OUTPUT_ON_FAILURE 1
  LOG_DOWNLOAD 1
  LOG_UPDATE 1
  LOG_CONFIGURE 1
  LOG_BUILD 1
  LOG_INSTALL 1)

set(PCRE2_INCLUDE_DIRS ${PCRE2_BINARY} CACHE PATH "PCRE2 headers" FORCE)
set(PCRE2_LIBRARIES ${PCRE2_BINARY}/libpcre2-8.a CACHE PATH "PCRE2 libraries" FORCE)
set(PCRE2_FOUND TRUE CACHE BOOL "Found PCRE2 libraries" FORCE)
