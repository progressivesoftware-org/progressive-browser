# SPDX-License-Identifier: AGPL-3.0-only
# Enable CMake's experimental `import std` support.
# Must be included before project(), where CXX is enabled.

if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.4)
  set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD
      "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
elseif(CMAKE_VERSION VERSION_GREATER_EQUAL 4.3)
  set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD
      "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
elseif(CMAKE_VERSION VERSION_GREATER_EQUAL 4.2)
  set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD
      "d0edc3af-4c50-42ea-a356-e2862fe7a444")
else()
  message(FATAL_ERROR
    "progressive-browser uses C++26 modules with `import std`, which needs "
    "CMake 4.2 or newer (found ${CMAKE_VERSION}).")
endif()

set(CMAKE_CXX_MODULE_STD 1)
