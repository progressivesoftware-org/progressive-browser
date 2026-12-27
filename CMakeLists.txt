# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 4.3.4 FATAL_ERROR)

# Progressive Browser: modular C++26 UI shell on the j4niwzis/mux stack
# (skiff, skiff-widgets, skiff-framework, Skia, SDL3) via cmake-everywhere,
# paired with pluggable pure-C11 engine modules (cef, nojs, stub) for both
# Desktop Linux and pure-FOSS Android NativeActivity builds.
include(${CMAKE_CURRENT_LIST_DIR}/cmake/import-std.cmake)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT COMMAND cme_declare_port AND NOT CMAKE_PROJECT_TOP_LEVEL_INCLUDES)
  set(CMAKE_PROJECT_TOP_LEVEL_INCLUDES ${CMAKE_CURRENT_LIST_DIR}/cmake/get_cme.cmake)
endif()

project(progressive-browser VERSION 0.1 LANGUAGES C CXX)

if(NOT PB_REVISION)
  find_program(GIT_EXECUTABLE NAMES git)
  if(GIT_EXECUTABLE)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE pb_revision OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    set(PB_REVISION "${pb_revision}" CACHE STRING
      "Short git commit hash embedded into the version string" FORCE)
  endif()
endif()
if(PB_REVISION)
  set(PB_VERSION_STRING "${PROJECT_VERSION}-${PB_REVISION}")
else()
  set(PB_VERSION_STRING "${PROJECT_VERSION}")
endif()

option(PB_GL "Draw on the GPU through OpenGL in addition to software raster" ON)
if(NOT PB_GL)
  add_compile_definitions(PB_FORCE_SOFTWARE=1)
endif()
add_compile_definitions(PB_VERSION_STRING="${PB_VERSION_STRING}")

# Modular engine & feature toggles.
option(PB_CEF "Enable live Chromium off-screen rendering via CEF pure C API (shorthand for PB_ENGINE=cef)" OFF)
set(PB_CEF_ROOT "" CACHE PATH "Path to unpacked CEF binary distribution")
set(PB_CONTENT_ROOT "" CACHE PATH "Path to unpacked Progressive Browser //content/ engine distribution (libpb_content.so)")
set(PB_CHROMIUM_PROFILE "trimmed" CACHE STRING
  "Chromium supply profile for PB_ENGINE=content: full | trimmed | hardened-no-jit | hardened-cfi")
set_property(CACHE PB_CHROMIUM_PROFILE PROPERTY STRINGS full trimmed hardened-no-jit hardened-cfi)
option(PB_HARDENED_MALLOC "Link desktop host shell with GrapheneOS hardened_malloc (Critique #20)" OFF)
set(PB_HARDENED_MALLOC_PATH "" CACHE FILEPATH "Optional explicit path to libhardened_malloc.so")
option(PB_ENABLE_CFI "Enable Clang Control Flow Integrity (-fsanitize=cfi) on desktop host shell (Critique #20)" OFF)

set(pb_default_engine "nojs")
if(PB_CEF AND NOT ANDROID)
  set(pb_default_engine "cef")
endif()
set(PB_ENGINE "${pb_default_engine}" CACHE STRING
  "Web engine backend module: cef | content | nojs | stub")
set_property(CACHE PB_ENGINE PROPERTY STRINGS cef content nojs stub)
if(PB_CEF AND NOT ANDROID AND PB_ENGINE STREQUAL "nojs")
  # Backwards compatibility for callers passing -DPB_CEF=ON without -DPB_ENGINE.
  set(PB_ENGINE "cef")
endif()
if(NOT PB_ENGINE MATCHES "^(cef|content|nojs|stub)$")
  message(FATAL_ERROR "Invalid PB_ENGINE='${PB_ENGINE}'; expected one of: cef, content, nojs, stub")
endif()
if(ANDROID AND PB_ENGINE STREQUAL "cef")
  message(FATAL_ERROR "PB_ENGINE=cef is not supported on Android; use PB_ENGINE=content, PB_ENGINE=nojs, or PB_ENGINE=stub")
endif()

set(pb_default_js OFF)
if(PB_ENGINE STREQUAL "cef" OR PB_ENGINE STREQUAL "content")
  set(pb_default_js ON)
endif()
option(PB_ENABLE_JS "Include JavaScript engine support (forced OFF on pb-nojs/stub)" ${pb_default_js})
if(NOT PB_ENGINE STREQUAL "cef" AND NOT PB_ENGINE STREQUAL "content")
  set(PB_ENABLE_JS OFF)
endif()

set(pb_default_ext OFF)
if(PB_ENGINE STREQUAL "cef" AND PB_ENABLE_JS)
  set(pb_default_ext ON)
endif()
option(PB_ENABLE_EXTENSIONS "Include PB-GeckoExt Firefox WebExtension runtime" ${pb_default_ext})
if(NOT PB_ENGINE STREQUAL "cef" OR NOT PB_ENABLE_JS)
  set(PB_ENABLE_EXTENSIONS OFF)
endif()

option(PB_ENABLE_IMAGE_FILTER "Include 3-layer image type & extension blocker" ON)
option(PB_ENABLE_CONTAINERS "Include Multi-Account Container isolation" ON)

set(pb_default_tls OFF)
if(PB_ENGINE STREQUAL "nojs")
  set(pb_default_tls ON)
endif()
option(PB_ENABLE_TLS "Include OpenSSL TLS 1.2/1.3 in pb-nojs" ${pb_default_tls})

message(STATUS
  "Progressive Browser modules: engine=${PB_ENGINE} js=${PB_ENABLE_JS} "
  "extensions=${PB_ENABLE_EXTENSIONS} tls=${PB_ENABLE_TLS} "
  "image_filter=${PB_ENABLE_IMAGE_FILTER} containers=${PB_ENABLE_CONTAINERS} "
  "android=${ANDROID}")

include(CheckCXXSymbolExists)
check_cxx_symbol_exists(__GLIBCXX__ "version" pb_libstdcxx)
if(pb_libstdcxx AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
   AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 23.1.4)
  message(FATAL_ERROR
    "progressive-browser with libstdc++ needs clang 23.1.4 or later "
    "(found ${CMAKE_CXX_COMPILER_VERSION})")
endif()

if(NOT COMMAND cme_provider)
  message(FATAL_ERROR
    "cmake-everywhere is not installed in this build. Configure the top-level "
    "directory so CMAKE_PROJECT_TOP_LEVEL_INCLUDES is processed.")
endif()

if(ANDROID)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  include(cmake/android.cmake)
endif()

set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
if(NOT ANDROID)
  set(CMAKE_BUILD_RPATH "$ORIGIN")
endif()

# Full BMIs in every build: avoids clang 23 crashes when importing non-inline
# deduced local-class definitions across modules.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-modules-reduced-bmi>)
  if(NOT ANDROID AND PB_ENABLE_CFI)
    add_compile_options(-fsanitize=cfi -fvisibility=hidden -flto=thin)
    add_link_options(-fsanitize=cfi -flto=thin)
  endif()
endif()
if(NOT ANDROID AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  # Protect pure-C11 engine/platform buffers without altering C++26 BMI hashes
  # (Critiques #20, #54: stack protector, stack-clash protection, signed wrap).
  add_compile_options(
    $<$<COMPILE_LANGUAGE:C>:-fstack-protector-strong>
    $<$<COMPILE_LANGUAGE:C>:-fstack-clash-protection>
    $<$<COMPILE_LANGUAGE:C>:-fwrapv>)
endif()

set(PB_CONSTEXPR_STEPS 300000000 CACHE STRING
  "clang -fconstexpr-steps shared by progressive-browser and its module stack")
set(pb_std_flags
  $<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang>:-fconstexpr-steps=${PB_CONSTEXPR_STEPS}>
  $<$<AND:$<COMPILE_LANG_AND_ID:CXX,Clang>,$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,23>>:-fno-experimental-new-constant-interpreter>)

# Pinned j4niwzis/mux family libraries (all support Desktop Linux + Android).
cme_declare_port(NAME splice PROVIDES splice
  GITHUB_REPOSITORY j4niwzis/splice
  GIT_TAG 3197b7cc3a4656916d09b4a49454a43b9bff5556
  VERSION 0.4.3
  LICENSE GPL-3.0-only
  TARGETS splice)
cme_options(splice "SPLICE_TESTS OFF")
cme_find_package(splice 0.4.3 REQUIRED)

cme_declare_port(NAME skiff PROVIDES skiff
  GITHUB_REPOSITORY j4niwzis/skiff
  GIT_TAG 4ed6367b24f8d7d67b6b9b3afc62d15732cff5a0
  VERSION 0.1.0
  LICENSE AGPL-3.0-only)
cme_declare_port(NAME skiff-widgets PROVIDES skiff-widgets skiff_widgets
  GITHUB_REPOSITORY j4niwzis/skiff-widgets
  GIT_TAG d1bcbf6288b34fa58e1e8f4cfb12ea582080130a
  VERSION 0.1.0
  LICENSE AGPL-3.0-only)
cme_declare_port(NAME skiff-framework PROVIDES skiff-framework skiff_framework
  GITHUB_REPOSITORY j4niwzis/skiff-framework
  GIT_TAG 3b32853da648774e44087d4343ca42c75283b8cd
  VERSION 0.1.0
  LICENSE AGPL-3.0-only)

set(pb_skiff_components fontmgr-directory text-shaping)
if(PB_GL)
  list(APPEND pb_skiff_components gl)
endif()
cme_options(skiff "SKIFF_WEB_DOM memory")
cme_options(skiff-framework
  "SKIFF_FRAMEWORK_APP OFF"
  "SKIFF_FRAMEWORK_SITE OFF"
  "SKIFF_FRAMEWORK_WINDOW ON"
  "SKIFF_FRAMEWORK_PAGE OFF")

if(NOT ANDROID AND UNIX AND NOT APPLE)
  cme_options(sdl3 "SDL_X11 ON" "SDL_WAYLAND ON")
endif()
cme_find_package(skiff 0.1.0 COMPONENTS ${pb_skiff_components} REQUIRED)
cme_find_package(SDL3 REQUIRED)
cme_find_package(skiff-widgets 0.1.0 REQUIRED)
cme_find_package(skiff-framework 0.1.0 REQUIRED)

if(PB_ENGINE STREQUAL "nojs" AND PB_ENABLE_TLS)
  cme_find_package(OpenSSL REQUIRED)
endif()

if(ANDROID)
  add_library(pb_android_runtime STATIC src/android_runtime.cc)
  set_target_properties(pb_android_runtime PROPERTIES
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  target_include_directories(pb_android_runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(pb_android_runtime PUBLIC SDL3::SDL3)
endif()

# Pure-C11 pluggable engine module implementing pb_engine_capi.h.
if(PB_ENGINE STREQUAL "cef")
  if(NOT PB_CEF_ROOT OR NOT EXISTS "${PB_CEF_ROOT}/Release/libcef.so")
    message(FATAL_ERROR
      "PB_ENGINE=cef requires PB_CEF_ROOT pointing to an unpacked CEF distribution "
      "containing Release/libcef.so (got '${PB_CEF_ROOT}')")
  endif()
  add_library(pb_engine_c STATIC src/engine/cef_capi.c)
  set_target_properties(pb_engine_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_include_directories(pb_engine_c
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE "${PB_CEF_ROOT}")
  target_link_libraries(pb_engine_c PUBLIC "${PB_CEF_ROOT}/Release/libcef.so" m pthread)
  file(GLOB pb_cef_release_items "${PB_CEF_ROOT}/Release/*")
  foreach(item IN LISTS pb_cef_release_items)
    get_filename_component(name "${item}" NAME)
    file(CREATE_LINK "${item}" "${CMAKE_CURRENT_BINARY_DIR}/${name}" SYMBOLIC)
  endforeach()
  file(GLOB pb_cef_resource_items "${PB_CEF_ROOT}/Resources/*")
  foreach(item IN LISTS pb_cef_resource_items)
    get_filename_component(name "${item}" NAME)
    file(CREATE_LINK "${item}" "${CMAKE_CURRENT_BINARY_DIR}/${name}" SYMBOLIC)
  endforeach()
elseif(PB_ENGINE STREQUAL "content")
  add_library(pb_engine_c STATIC src/engine/content_capi.c)
  set_target_properties(pb_engine_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_include_directories(pb_engine_c PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_definitions(pb_engine_c PRIVATE PB_CHROMIUM_PROFILE="${PB_CHROMIUM_PROFILE}")
  target_link_libraries(pb_engine_c PUBLIC dl)
  if(PB_CONTENT_ROOT AND EXISTS "${PB_CONTENT_ROOT}/libpb_content.so")
    if(ANDROID)
      list(APPEND PB_ANDROID_EXTRA_LIBRARIES "${PB_CONTENT_ROOT}/libpb_content.so")
      list(APPEND PB_ANDROID_LIBRARY_DIRS "${PB_CONTENT_ROOT}")
      foreach(pb_asset icudtl.dat snapshot_blob.bin snapshot_blob_64.bin
                        v8_context_snapshot.bin v8_context_snapshot_64.bin)
        if(EXISTS "${PB_CONTENT_ROOT}/${pb_asset}")
          list(APPEND PB_ANDROID_EXTRA_ASSETS "${PB_CONTENT_ROOT}/${pb_asset}")
        endif()
      endforeach()
      file(GLOB pb_content_paks "${PB_CONTENT_ROOT}/*.pak")
      list(APPEND PB_ANDROID_EXTRA_ASSETS ${pb_content_paks})
    else()
      file(GLOB pb_content_items "${PB_CONTENT_ROOT}/*")
      foreach(item IN LISTS pb_content_items)
        get_filename_component(name "${item}" NAME)
        file(CREATE_LINK "${item}" "${CMAKE_CURRENT_BINARY_DIR}/${name}" SYMBOLIC)
      endforeach()
    endif()
  endif()
elseif(PB_ENGINE STREQUAL "nojs")
  add_library(pb_engine_c STATIC src/engine/nojs_capi.c)
  set_target_properties(pb_engine_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_include_directories(pb_engine_c PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(pb_engine_c PUBLIC m)
  if(NOT ANDROID)
    target_link_libraries(pb_engine_c PUBLIC pthread)
  else()
    target_link_libraries(pb_engine_c PUBLIC pb_android_runtime)
  endif()
  if(PB_ENABLE_TLS)
    target_link_libraries(pb_engine_c PUBLIC OpenSSL::SSL OpenSSL::Crypto)
  endif()
else()
  add_library(pb_engine_c STATIC src/engine/stub_capi.c)
  set_target_properties(pb_engine_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_include_directories(pb_engine_c PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()

target_compile_definitions(pb_engine_c PUBLIC
  PB_ENABLE_JS=$<BOOL:${PB_ENABLE_JS}>
  PB_ENABLE_EXTENSIONS=$<BOOL:${PB_ENABLE_EXTENSIONS}>
  PB_ENABLE_IMAGE_FILTER=$<BOOL:${PB_ENABLE_IMAGE_FILTER}>
  PB_ENABLE_CONTAINERS=$<BOOL:${PB_ENABLE_CONTAINERS}>
  PB_ENABLE_TLS=$<BOOL:${PB_ENABLE_TLS}>)

# Pure-C SDL3 window/clipboard helpers (avoids C++26 module header pollution).
add_library(pb_platform_c STATIC src/platform/window_actions.c)
set_target_properties(pb_platform_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_include_directories(pb_platform_c PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(pb_platform_c PUBLIC SDL3::SDL3)

# Browser model, typed requests, profile persistence, and engine boundary.
add_library(pb_core)
target_sources(pb_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/core.cc src/requests.cc src/storage.cc src/engine.cc)
target_compile_features(pb_core PUBLIC cxx_std_26)
target_compile_options(pb_core PUBLIC ${pb_std_flags})
target_link_libraries(pb_core PUBLIC splice pb_engine_c)

# Native Firefox-like UI shell on skiff + Skia + SDL3.
add_library(pb_ui)
target_sources(pb_ui PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/platform/drawn.cc src/platform/kept.cc
        src/ui/tokens.cc src/ui/icons.cc src/ui/window.cc src/ui.cc)
target_compile_features(pb_ui PUBLIC cxx_std_26)
target_compile_options(pb_ui PUBLIC ${pb_std_flags})
target_link_libraries(pb_ui PUBLIC pb_core SDL3::SDL3 skiff::skiff skiff::widgets skiff::window)

if(ANDROID)
  if(PB_ENGINE STREQUAL "content" AND NOT DEFINED PB_ANDROID_MANIFEST)
    # Use multi-process isolatedProcess=true sandbox manifest for //content/ APKs (Critique #21).
    set(PB_ANDROID_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/android/AndroidManifest-content.xml"
        CACHE FILEPATH "Application manifest")
  endif()
  add_library(progressive_browser SHARED
    src/main.cc src/main_android.cc src/window_host.cc)
  # NativeActivity runs on a modest pthread stack; guard against large locals.
  set_property(SOURCE src/main.cc APPEND PROPERTY COMPILE_OPTIONS
    -Wframe-larger-than=65536 -Werror=frame-larger-than)
  target_sources(progressive_browser PRIVATE FILE_SET CXX_MODULES BASE_DIRS src
    FILES src/app/program.cc)
  target_compile_features(progressive_browser PRIVATE cxx_std_26)
  target_link_libraries(progressive_browser PRIVATE
    pb_ui pb_core pb_platform_c pb_android_runtime log)
  if(MANDK_ROOT)
    target_link_libraries(progressive_browser PRIVATE c++ c++abi unwind)
  endif()
  target_link_options(progressive_browser PRIVATE ${PB_ANDROID_LINK_OPTIONS})
  include(cmake/android-apk.cmake)
  pb_add_android_apk(progressive_browser)
else()
  add_executable(progressive-browser
    src/main.cc src/main_desktop.cc src/window_host.cc)
  target_sources(progressive-browser PRIVATE FILE_SET CXX_MODULES BASE_DIRS src
    FILES src/app/program.cc)
  target_compile_features(progressive-browser PRIVATE cxx_std_26)
  # Critique #20: Full RELRO + immediate binding + NX stack ELF hardening
  # + opt-in GrapheneOS hardened_malloc (Clang CFI applied uniformly above).
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_link_options(progressive-browser PRIVATE
      "LINKER:-z,relro" "LINKER:-z,now" "LINKER:-z,noexecstack")
  endif()
  if(PB_HARDENED_MALLOC)
    if(PB_HARDENED_MALLOC_PATH AND EXISTS "${PB_HARDENED_MALLOC_PATH}")
      set(pb_hm_lib "${PB_HARDENED_MALLOC_PATH}")
    else()
      find_library(pb_hm_lib NAMES hardened_malloc hardened_malloc-light REQUIRED)
    endif()
    message(STATUS "Progressive Browser allocator hardening: linking ${pb_hm_lib}")
    target_link_libraries(progressive-browser PRIVATE "${pb_hm_lib}")
  endif()
  target_link_libraries(progressive-browser PRIVATE pb_ui pb_core pb_platform_c)
endif()

# Normalize C++26 module flags across all C++ targets in the build tree so
# CMake synthesizes a single compatible `std` BMI for Clang 23.
function(pb_targets_under dir out)
  get_property(found DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
  get_property(subdirectories DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
  foreach(subdirectory IN LISTS subdirectories)
    pb_targets_under(${subdirectory} more)
    list(APPEND found ${more})
  endforeach()
  set(${out} ${found} PARENT_SCOPE)
endfunction()
pb_targets_under(${CMAKE_CURRENT_SOURCE_DIR} pb_all_targets)
foreach(target IN LISTS pb_all_targets)
  if(target STREQUAL "pb_engine_c" OR target STREQUAL "pb_platform_c"
     OR target STREQUAL "pb_android_runtime")
    continue()
  endif()
  get_target_property(module_sets ${target} CXX_MODULE_SETS)
  get_target_property(imported ${target} IMPORTED)
  get_target_property(kind ${target} TYPE)
  if(NOT imported AND kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
    set_target_properties(${target} PROPERTIES
      INTERPROCEDURAL_OPTIMIZATION OFF
      INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
  endif()
  if(NOT imported AND (module_sets OR
      (target MATCHES "^(pb_|progressive-browser|progressive_browser)" AND
       kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")))
    set_target_properties(${target} PROPERTIES
      CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  endif()
  if(module_sets AND NOT imported AND NOT target MATCHES "^(pb_|progressive-browser|progressive_browser)")
    target_compile_options(${target} PUBLIC ${pb_std_flags})
  endif()
endforeach()
