// SPDX-License-Identifier: AGPL-3.0-only
// android_runtime.h: Android NativeActivity storage/XDG initialization and
// JNI X509TrustManagerExtensions TLS certificate verification bridge for the
// pure-C11 pb-nojs engine.
#ifndef PB_ANDROID_RUNTIME_H
#define PB_ANDROID_RUNTIME_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Initializes Android internal/cache storage paths and populates HOME and
// XDG_*_HOME environment variables so pb.storage persists profile data without
// platform-specific changes. Returns 1 on success, 0 on failure.
int pb_android_initialize(void);

// Asks Android's X509TrustManagerExtensions whether the server's DER-encoded
// certificate chain (leaf first) is trusted for the given hostname.
// Returns 1 if trusted, 0 if rejected (writing an optional reason to why).
int pb_android_trusts(const unsigned char *const *certificates,
                      const size_t *sizes, size_t count, const char *host,
                      char *why, size_t capacity);

// Returns the process JavaVM so a dlopen()'d engine library can be initialized
// exactly like System.loadLibrary() would (dlopen skips JNI_OnLoad). Returns
// NULL when no JVM is attached.
void *pb_android_java_vm(void);

// Records the ANativeActivity AAssetManager (from ANativeActivity_onCreate) so
// APK assets are read through the NDK API without android/asset_manager_jni.h,
// which the minimal pure-FOSS NDK toolchain does not ship.
void pb_android_set_asset_manager(void *manager);

#ifdef __cplusplus
}
#endif

#endif // PB_ANDROID_RUNTIME_H
