# SPDX-License-Identifier: AGPL-3.0-only
# Pure-FOSS Gradle-free Android APK packaging (aapt2 + sdl-native-dex +
# tools/android_apk.py + zipalign + source-built apksigner.jar).
function(pb_add_android_apk target)
  set(PB_ANDROID_FRAMEWORK_RES_APK "${MANDK_ROOT}/tools/framework-res.apk" CACHE FILEPATH "AOSP framework resource APK")
  set(PB_ANDROID_APKSIGNER_JAR "${MANDK_ROOT}/tools/apksigner.jar" CACHE FILEPATH "Source-built apksigner JAR")
  set(PB_ANDROID_TARGET_API 35 CACHE STRING "APK target API")
  set(PB_ANDROID_MIN_API 21 CACHE STRING "APK minimum API")
  set(PB_ANDROID_VERSION_CODE 1 CACHE STRING "Monotonic APK version code")
  option(PB_ANDROID_TEST_KEY "Sign APKs with the repository test key" ON)
  if(NOT DEFINED PB_ANDROID_LIBRARY_DIRS)
    set(PB_ANDROID_LIBRARY_DIRS "" CACHE STRING "Additional Android runtime library search directories")
  endif()
  if(NOT DEFINED PB_ANDROID_EXTRA_LIBRARIES)
    set(PB_ANDROID_EXTRA_LIBRARIES "" CACHE STRING "Additional shared libraries bundled into APK lib/<abi>/")
  endif()
  if(NOT DEFINED PB_ANDROID_EXTRA_ASSETS)
    set(PB_ANDROID_EXTRA_ASSETS "" CACHE STRING "Additional runtime data files bundled into APK assets/")
  endif()

  if(PB_ANDROID_MIN_API LESS 21 OR PB_ANDROID_TARGET_API LESS PB_ANDROID_MIN_API)
    message(FATAL_ERROR "Android packaging requires 21 <= PB_ANDROID_MIN_API <= PB_ANDROID_TARGET_API")
  endif()
  if(PB_ANDROID_MIN_API LESS 24)
    set(v1_signing true)
  else()
    set(v1_signing false)
  endif()
  foreach(input PB_ANDROID_FRAMEWORK_RES_APK PB_ANDROID_APKSIGNER_JAR)
    if(NOT EXISTS "${${input}}")
      message(FATAL_ERROR "Set ${input} to an existing file (currently '${${input}}')")
    endif()
  endforeach()

  find_program(PB_AAPT2 aapt2 REQUIRED NO_CMAKE_FIND_ROOT_PATH)
  find_program(PB_ZIPALIGN zipalign REQUIRED NO_CMAKE_FIND_ROOT_PATH)
  find_program(PB_JAVA java REQUIRED NO_CMAKE_FIND_ROOT_PATH)
  find_program(PB_READELF NAMES llvm-readelf readelf REQUIRED NO_CMAKE_FIND_ROOT_PATH)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)

  get_target_property(sdl_source SDL3::SDL3 SOURCE_DIR)
  if(NOT EXISTS "${sdl_source}/build-scripts/native-activity/dex/CMakeLists.txt")
    message(FATAL_ERROR "Android packaging requires the native SDL fork built from source")
  endif()
  cme_declare_port(NAME sdl-native-dex PROVIDES sdl-native-dex VERSION 1.0
    SOURCE_DIR "${sdl_source}/build-scripts/native-activity/dex" MACHINE build
    PROGRAMS "sdl-native-dex=sdl::native-dex" TARGETS sdl::native-dex)
  find_package(sdl-native-dex REQUIRED)

  set(out "${CMAKE_BINARY_DIR}/apk")
  file(MAKE_DIRECTORY "${out}")
  set(PB_ANDROID_MANIFEST "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../android/AndroidManifest.xml"
      CACHE FILEPATH "Application manifest")
  set(manifest "${PB_ANDROID_MANIFEST}")
  set(packager "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/android_apk.py")

  set(search --library-dir "${CMAKE_BINARY_DIR}")
  foreach(dir IN LISTS CMAKE_PREFIX_PATH PB_ANDROID_LIBRARY_DIRS)
    list(APPEND search --library-dir "${dir}")
  endforeach()

  add_custom_command(OUTPUT "${out}/classes.dex"
    COMMAND "${sdl-native-dex_PROGRAM}" --out "${out}/classes.dex"
      --library "$<TARGET_FILE_BASE_NAME:${target}>"
    DEPENDS "${sdl-native-dex_PROGRAM}" VERBATIM)

  foreach(variant stripped debug)
    set(debug_mode)
    if(variant STREQUAL "debug")
      set(debug_mode --debug-mode)
    endif()
    file(MAKE_DIRECTORY "${out}/${variant}")
    add_custom_command(OUTPUT "${out}/${variant}/pb-resources.apk"
      COMMAND "${PB_AAPT2}" link -o "${out}/${variant}/pb-resources.apk"
        --manifest "${manifest}" -I "${PB_ANDROID_FRAMEWORK_RES_APK}"
        --min-sdk-version "${PB_ANDROID_MIN_API}" --target-sdk-version "${PB_ANDROID_TARGET_API}"
        --version-code "${PB_ANDROID_VERSION_CODE}" --version-name "${PROJECT_VERSION}"
        ${debug_mode}
      DEPENDS "${manifest}" "${PB_ANDROID_FRAMEWORK_RES_APK}" VERBATIM)
  endforeach()

  if(CMAKE_STRIP)
    set(pb_strip "${CMAKE_STRIP}")
  else()
    find_program(pb_strip NAMES llvm-strip llvm-strip-23 REQUIRED NO_CMAKE_FIND_ROOT_PATH)
  endif()

  set(test_keystore "${PROJECT_SOURCE_DIR}/android/test-signing.p12")
  set(extra_lib_args)
  foreach(elib IN LISTS PB_ANDROID_EXTRA_LIBRARIES)
    list(APPEND extra_lib_args --library "${elib}")
  endforeach()
  set(extra_asset_args)
  foreach(easset IN LISTS PB_ANDROID_EXTRA_ASSETS)
    list(APPEND extra_asset_args --asset "${easset}")
  endforeach()
  foreach(variant stripped debug)
    set(variant_out "${out}/${variant}")
    file(MAKE_DIRECTORY "${variant_out}")
    set(strip_args)
    if(variant STREQUAL "stripped")
      set(strip_args --strip-tool "${pb_strip}")
    endif()
    add_custom_command(OUTPUT "${variant_out}/progressive-browser-unsigned.apk"
      COMMAND "${Python3_EXECUTABLE}" "${packager}"
        --resources "${variant_out}/pb-resources.apk" --dex "${out}/classes.dex"
        --library "$<TARGET_FILE:${target}>" ${extra_lib_args} ${extra_asset_args} ${strip_args}
        ${search} --readelf "${PB_READELF}" --abi "${PB_ANDROID_ABI}"
        --out "${variant_out}/progressive-browser-unaligned.apk"
      COMMAND "${PB_ZIPALIGN}" -f 4
        "${variant_out}/progressive-browser-unaligned.apk"
        "${variant_out}/progressive-browser-unsigned.apk"
      COMMAND "${PB_ZIPALIGN}" -c 4 "${variant_out}/progressive-browser-unsigned.apk"
      DEPENDS ${target} ${PB_ANDROID_EXTRA_LIBRARIES} ${PB_ANDROID_EXTRA_ASSETS} "${out}/classes.dex" "${variant_out}/pb-resources.apk"
        "${packager}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../android/abis.json"
      VERBATIM COMMAND_EXPAND_LISTS)
    add_custom_target(pb-apk-${variant}-unsigned
      DEPENDS "${variant_out}/progressive-browser-unsigned.apk")
    if(PB_ANDROID_TEST_KEY)
      add_custom_command(OUTPUT "${variant_out}/progressive-browser-test-signed.apk"
        COMMAND "${PB_JAVA}" -jar "${PB_ANDROID_APKSIGNER_JAR}" sign
          --ks "${test_keystore}" --ks-type PKCS12 --ks-key-alias androiddebugkey
          --ks-pass pass:android --key-pass pass:android
          --min-sdk-version "${PB_ANDROID_MIN_API}"
          --v1-signing-enabled ${v1_signing}
          --v2-signing-enabled true --v3-signing-enabled true
          --out "${variant_out}/progressive-browser-test-signed.apk"
          "${variant_out}/progressive-browser-unsigned.apk"
        COMMAND "${PB_JAVA}" -jar "${PB_ANDROID_APKSIGNER_JAR}" verify
          --min-sdk-version "${PB_ANDROID_MIN_API}"
          "${variant_out}/progressive-browser-test-signed.apk"
        DEPENDS "${variant_out}/progressive-browser-unsigned.apk"
          "${test_keystore}" "${PB_ANDROID_APKSIGNER_JAR}" VERBATIM)
      add_custom_target(pb-apk-${variant}
        DEPENDS "${variant_out}/progressive-browser-test-signed.apk")
    else()
      add_custom_target(pb-apk-${variant}
        DEPENDS "${variant_out}/progressive-browser-unsigned.apk")
    endif()
  endforeach()

  add_custom_command(OUTPUT "${out}/progressive-browser-unsigned.apk"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${out}/stripped/progressive-browser-unsigned.apk"
      "${out}/progressive-browser-unsigned.apk"
    DEPENDS "${out}/stripped/progressive-browser-unsigned.apk" VERBATIM)
  add_custom_target(pb-apk-unsigned DEPENDS "${out}/progressive-browser-unsigned.apk")
  if(PB_ANDROID_TEST_KEY)
    add_custom_command(OUTPUT "${out}/progressive-browser-test-signed.apk"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${out}/stripped/progressive-browser-test-signed.apk"
        "${out}/progressive-browser-test-signed.apk"
      DEPENDS "${out}/stripped/progressive-browser-test-signed.apk" VERBATIM)
    add_custom_target(pb-apk DEPENDS "${out}/progressive-browser-test-signed.apk" pb-apk-debug)
  else()
    add_custom_target(pb-apk DEPENDS pb-apk-unsigned pb-apk-debug)
  endif()
endfunction()
