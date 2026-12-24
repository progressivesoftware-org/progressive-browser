# SPDX-License-Identifier: AGPL-3.0-only
# Pure-FOSS Android cross-compilation configuration using
# j4niwzis/minimal-android-ndk.cpp + j4niwzis/SDL NativeActivity fork.
file(READ "${CMAKE_CURRENT_LIST_DIR}/../android/abis.json" pb_abis)
string(JSON pb_abi_count LENGTH "${pb_abis}")
math(EXPR pb_abi_last "${pb_abi_count} - 1")
unset(PB_ANDROID_ABI)
foreach(index RANGE ${pb_abi_last})
  string(JSON abi MEMBER "${pb_abis}" ${index})
  string(JSON triple GET "${pb_abis}" ${abi} target triple)
  string(JSON sysroot_triple ERROR_VARIABLE none GET "${pb_abis}" ${abi} target sysroot-triple)
  if(none)
    set(sysroot_triple "${triple}")
  endif()
  string(REGEX REPLACE "-.*$" "" processor "${sysroot_triple}")
  if(CMAKE_SYSTEM_PROCESSOR STREQUAL processor)
    set(PB_ANDROID_ABI "${abi}")
  endif()
endforeach()
if(NOT DEFINED PB_ANDROID_ABI)
  message(FATAL_ERROR "No Android ABI in android/abis.json matches ${CMAKE_SYSTEM_PROCESSOR}")
endif()

# AOSP headers declare getentropy even below API 28; keep OpenSSL's kernel
# getrandom path on older Android API levels.
cme_declare_port(NAME openssl PATCHES
  "${CMAKE_CURRENT_LIST_DIR}/patches/openssl-android-getentropy.patch")

set(PB_ANDROID_NATIVE_APP_GLUE "${MANDK_ROOT}/src/ndk/sources/android/native_app_glue"
    CACHE PATH "AOSP native_app_glue source directory")
set(PB_ANDROID_SDL_SOURCE_DIR "" CACHE PATH "Optional local checkout of the native SDL fork")
set(pb_sdl_source)
if(PB_ANDROID_SDL_SOURCE_DIR)
  list(APPEND pb_sdl_source SOURCE_DIR "${PB_ANDROID_SDL_SOURCE_DIR}")
endif()
cme_declare_port(NAME sdl3 PROVIDES SDL3 sdl3 VERSION 3.5.0
  GITHUB_REPOSITORY j4niwzis/SDL GIT_TAG 91c08de87b43fdecc824464fcce15499ccbc7101
  ${pb_sdl_source} LICENSE Zlib TARGETS SDL3::SDL3)
# Static SDL3 linked into libprogressive_browser.so; its JNI_OnLoad is exported
# by android/exports.map and loaded by the generated classes.dex bridge.
cme_options(sdl3 "SDL_ANDROID_NATIVE_ACTIVITY ON" "SDL_ANDROID_JAR OFF"
  "SDL_SHARED OFF" "SDL_STATIC ON" "SDL_INSTALL OFF" "SDL_VULKAN OFF"
  "SDL_ANDROID_NATIVE_APP_GLUE ${PB_ANDROID_NATIVE_APP_GLUE}")
set(CME_SYSTEM_SDL3 OFF)

# Hide all non-exported symbols; Android 15+ 16 KB page alignment.
string(APPEND CMAKE_C_FLAGS " -fvisibility=hidden")
string(APPEND CMAKE_CXX_FLAGS " -fvisibility=hidden -fvisibility-inlines-hidden")
set(PB_ANDROID_LINK_OPTIONS
  "LINKER:-z,max-page-size=16384"
  "LINKER:--no-undefined"
  "LINKER:--version-script=${CMAKE_CURRENT_LIST_DIR}/../android/exports.map"
  "LINKER:--build-id=sha1")
