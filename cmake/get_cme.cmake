# SPDX-License-Identifier: AGPL-3.0-only
# cmake-everywhere: pinned dependency provider, loaded via
# CMAKE_PROJECT_TOP_LEVEL_INCLUDES before project().

set(CME_PINNED "v0.2.77")
set(CME_PINNED_SHA256 "5f1a7dec38903ab7f7698c6e5a5e73b37da8cb94b1ee3640fb74c07bedae5bb6")
set(CME_PINNED_URL
  "https://github.com/j4niwzis/cmake-everywhere/releases/download/v0.2.77/cmake-everywhere-0.2.77.tar.gz")

if(NOT "${CME_PIN_APPLIED}" STREQUAL "${CME_PINNED}")
  set(CME_VERSION "${CME_PINNED}" CACHE STRING
    "cmake-everywhere release" FORCE)
  set(CME_SHA256 "${CME_PINNED_SHA256}" CACHE STRING
    "Digest of the pinned cmake-everywhere archive" FORCE)
  set(CME_URL "${CME_PINNED_URL}" CACHE STRING
    "Download URL of the pinned cmake-everywhere archive" FORCE)
  set(CME_PIN_APPLIED "${CME_PINNED}" CACHE INTERNAL
    "Pin applied to this build directory")
endif()
set(CME_URL "${CME_PINNED_URL}" CACHE STRING
  "Download URL of the pinned cmake-everywhere archive")
set(CME_SOURCE_DIR "${CMAKE_BINARY_DIR}/_cme" CACHE PATH
  "Directory where cmake-everywhere is unpacked")

set(cme_stamp "${CME_SOURCE_DIR}/.cme-revision")
set(cme_have "")
if(EXISTS "${cme_stamp}")
  file(READ "${cme_stamp}" cme_have)
  string(STRIP "${cme_have}" cme_have)
endif()

if(NOT EXISTS "${CME_SOURCE_DIR}/cmake-everywhere.cmake"
   OR NOT cme_have STREQUAL "${CME_VERSION}")
  set(CME_ARCHIVE "" CACHE FILEPATH
    "Pre-fetched cmake-everywhere archive for offline builds")
  set(archive "${CMAKE_BINARY_DIR}/cme-${CME_VERSION}.tar.gz")
  if(CME_ARCHIVE)
    if(NOT EXISTS "${CME_ARCHIVE}")
      message(FATAL_ERROR
        "cmake-everywhere: CME_ARCHIVE '${CME_ARCHIVE}' does not exist")
    endif()
    file(SHA256 "${CME_ARCHIVE}" have)
    if(NOT have STREQUAL CME_SHA256)
      message(FATAL_ERROR
        "cmake-everywhere: '${CME_ARCHIVE}' hashes to ${have}, expected ${CME_SHA256}")
    endif()
    file(COPY_FILE "${CME_ARCHIVE}" "${archive}")
  else()
    message(STATUS "cmake-everywhere: fetching ${CME_VERSION}")
    file(DOWNLOAD "${CME_URL}" "${archive}"
      STATUS status EXPECTED_HASH SHA256=${CME_SHA256} TLS_VERIFY ON)
    list(GET status 0 code)
    if(NOT code EQUAL 0)
      list(GET status 1 reason)
      message(FATAL_ERROR "cmake-everywhere: cannot fetch ${CME_VERSION}: ${reason}")
    endif()
  endif()
  file(ARCHIVE_EXTRACT INPUT "${archive}"
       DESTINATION "${CMAKE_BINARY_DIR}/_cme-unpack")
  file(GLOB unpacked "${CMAKE_BINARY_DIR}/_cme-unpack/*")
  list(GET unpacked 0 root)
  file(REMOVE_RECURSE "${CME_SOURCE_DIR}")
  file(RENAME "${root}" "${CME_SOURCE_DIR}")
  file(WRITE "${cme_stamp}" "${CME_VERSION}\n")
endif()

include("${CME_SOURCE_DIR}/cmake-everywhere.cmake")
