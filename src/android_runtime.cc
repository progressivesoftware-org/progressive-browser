// SPDX-License-Identifier: AGPL-3.0-only
// android_runtime.cc: Android platform bridge for Progressive Browser.
// Adapted from the j4niwzis/mux Android runtime design:
// - maps SDL internal/cache paths to HOME and XDG_*_HOME so pb.storage works
//   transparently on Android;
// - delegates OpenSSL TLS server certificate verification to Android's system
//   X509TrustManagerExtensions via JNI on a standard pthread stack.
#include "android_runtime.h"

#include <SDL3/SDL.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <mutex>
#include <string_view>
#include <vector>

namespace {

struct jni_frame {
  JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  bool ready = env && env->PushLocalFrame(64) == JNI_OK;
  ~jni_frame() {
    if (env && env->ExceptionCheck()) {
      env->ExceptionDescribe();
      env->ExceptionClear();
    }
    if (ready)
      env->PopLocalFrame(nullptr);
  }
};

// Pure-FOSS APKs ship zero Chromium Java classes, so Chromium's
// base::android::OpenApkAsset() (JNI into org.chromium.base.ApkAssets) cannot be
// used for icudtl.dat / pb_content.pak / V8 snapshots. Extract them from the APK
// through the NDK AAssetManager into app-private storage instead, then point
// libpb_content.so at the real files via PB_ANDROID_ASSETS_DIR.
bool is_engine_asset(const char *name) {
  if (!name)
    return false;
  const std::string_view n(name);
  if (n.size() > 4 && n.substr(n.size() - 4) == ".pak")
    return true;
  return n == "icudtl.dat" || n == "snapshot_blob_64.bin" ||
         n == "snapshot_blob_32.bin" || n == "v8_context_snapshot_64.bin" ||
         n == "v8_context_snapshot_32.bin";
}

bool extract_one_asset(AAssetManager *manager, const char *name,
                       const std::filesystem::path &dst) {
  AAsset *asset = AAssetManager_open(manager, name, AASSET_MODE_STREAMING);
  if (!asset)
    return false;
  const off64_t expected = AAsset_getLength64(asset);
  std::error_code ec;
  const auto existing = std::filesystem::file_size(dst, ec);
  if (!ec && static_cast<off64_t>(existing) == expected) {
    AAsset_close(asset);
    return true;
  }
  bool ok = true;
  std::FILE *out = std::fopen(dst.c_str(), "wb");
  if (!out) {
    AAsset_close(asset);
    return false;
  }
  std::vector<char> buffer(1u << 16);
  off64_t total = 0;
  for (;;) {
    const int got = AAsset_read(asset, buffer.data(), buffer.size());
    if (got < 0) {
      ok = false;
      break;
    }
    if (got == 0)
      break;
    if (std::fwrite(buffer.data(), 1, static_cast<size_t>(got), out) !=
        static_cast<size_t>(got)) {
      ok = false;
      break;
    }
    total += got;
  }
  if (std::fclose(out) != 0)
    ok = false;
  AAsset_close(asset);
  if (ok && total != expected)
    ok = false;
  if (!ok)
    std::filesystem::remove(dst, ec);
  return ok;
}

// Returns the extraction directory (empty on failure).
std::filesystem::path prepare_engine_assets(
    JNIEnv *env, jobject activity, const std::filesystem::path &files_root) {
  const auto dir = files_root / "pb-assets";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (!activity || !env)
    return {};
  jclass activity_class = env->GetObjectClass(activity);
  if (!activity_class)
    return {};
  const jmethodID get_assets = env->GetMethodID(
      activity_class, "getAssets", "()Landroid/content/res/AssetManager;");
  jobject java_manager =
      get_assets ? env->CallObjectMethod(activity, get_assets) : nullptr;
  if (!java_manager || env->ExceptionCheck()) {
    env->ExceptionClear();
    return {};
  }
  AAssetManager *manager = AAssetManager_fromJava(env, java_manager);
  if (!manager)
    return {};
  AAssetDir *root = AAssetManager_openDir(manager, "");
  if (!root)
    return {};
  while (const char *name = AAssetDir_getNextFileName(root)) {
    if (!is_engine_asset(name))
      continue;
    (void)extract_one_asset(manager, name, dir / name);
  }
  AAssetDir_close(root);
  return dir;
}

bool verify_android_chain(const unsigned char *const *certificates,
                          const size_t *sizes, size_t count, const char *host,
                          char *why, size_t capacity) {
  const auto fail = [&](const char *text) {
    if (why && capacity) {
      std::strncpy(why, text ? text : "not trusted", capacity - 1);
      why[capacity - 1] = '\0';
    }
    return false;
  };

  jni_frame jni;
  if (!jni.ready || count == 0 || !certificates || !sizes || !host)
    return fail("Android JNI unavailable for TLS verification");
  JNIEnv *env = jni.env;

  static jobject extensions = nullptr;
  static std::mutex init_mu;
  {
    const std::lock_guard<std::mutex> lock(init_mu);
    if (!extensions) {
      auto factory_cls = env->FindClass("javax/net/ssl/TrustManagerFactory");
      if (!factory_cls || env->ExceptionCheck())
        return fail("TrustManagerFactory class not found");
      auto alg = env->CallStaticObjectMethod(
          factory_cls,
          env->GetStaticMethodID(factory_cls, "getDefaultAlgorithm",
                                 "()Ljava/lang/String;"));
      auto factory = env->CallStaticObjectMethod(
          factory_cls,
          env->GetStaticMethodID(
              factory_cls, "getInstance",
              "(Ljava/lang/String;)Ljavax/net/ssl/TrustManagerFactory;"),
          alg);
      if (!factory || env->ExceptionCheck())
        return fail("no trust manager factory");
      env->CallVoidMethod(
          factory,
          env->GetMethodID(factory_cls, "init", "(Ljava/security/KeyStore;)V"),
          nullptr);
      if (env->ExceptionCheck())
        return fail("trust manager factory init failed");
      auto managers = static_cast<jobjectArray>(env->CallObjectMethod(
          factory,
          env->GetMethodID(factory_cls, "getTrustManagers",
                           "()[Ljavax/net/ssl/TrustManager;")));
      if (!managers || env->ExceptionCheck())
        return fail("no trust managers");
      auto trust_cls = env->FindClass("javax/net/ssl/X509TrustManager");
      jobject manager = nullptr;
      const jsize len = env->GetArrayLength(managers);
      for (jsize i = 0; !manager && i < len; ++i) {
        jobject one = env->GetObjectArrayElement(managers, i);
        if (one && env->IsInstanceOf(one, trust_cls))
          manager = one;
      }
      if (!manager)
        return fail("no X.509 trust manager");
      auto ext_cls = env->FindClass("android/net/http/X509TrustManagerExtensions");
      auto made = env->NewObject(
          ext_cls,
          env->GetMethodID(ext_cls, "<init>",
                           "(Ljavax/net/ssl/X509TrustManager;)V"),
          manager);
      if (!made || env->ExceptionCheck())
        return fail("no X509TrustManagerExtensions");
      extensions = env->NewGlobalRef(made);
    }
  }

  auto cf_cls = env->FindClass("java/security/cert/CertificateFactory");
  auto cf = env->CallStaticObjectMethod(
      cf_cls,
      env->GetStaticMethodID(
          cf_cls, "getInstance",
          "(Ljava/lang/String;)Ljava/security/cert/CertificateFactory;"),
      env->NewStringUTF("X.509"));
  if (!cf || env->ExceptionCheck())
    return fail("no X.509 certificate factory");

  auto stream_cls = env->FindClass("java/io/ByteArrayInputStream");
  auto x509_cls = env->FindClass("java/security/cert/X509Certificate");
  auto stream_ctor = env->GetMethodID(stream_cls, "<init>", "([B)V");
  auto gen_cert = env->GetMethodID(
      cf_cls, "generateCertificate",
      "(Ljava/io/InputStream;)Ljava/security/cert/Certificate;");
  auto chain = env->NewObjectArray(static_cast<jsize>(count), x509_cls, nullptr);
  if (!chain || env->ExceptionCheck())
    return fail("certificate array allocation failed");

  for (size_t i = 0; i < count; ++i) {
    std::vector<jbyte> bytes(sizes[i]);
    for (size_t b = 0; b < sizes[i]; ++b)
      bytes[b] = static_cast<jbyte>(certificates[i][b]);
    auto arr = env->NewByteArray(static_cast<jsize>(bytes.size()));
    env->SetByteArrayRegion(arr, 0, static_cast<jsize>(bytes.size()),
                            bytes.data());
    auto stream = env->NewObject(stream_cls, stream_ctor, arr);
    auto cert = env->CallObjectMethod(cf, gen_cert, stream);
    if (!cert || env->ExceptionCheck())
      return fail("certificate could not be parsed by Android");
    env->SetObjectArrayElement(chain, static_cast<jsize>(i), cert);
    env->DeleteLocalRef(cert);
    env->DeleteLocalRef(stream);
    env->DeleteLocalRef(arr);
  }

  auto ext_cls = env->GetObjectClass(extensions);
  env->CallObjectMethod(
      extensions,
      env->GetMethodID(
          ext_cls, "checkServerTrusted",
          "([Ljava/security/cert/X509Certificate;Ljava/lang/String;"
          "Ljava/lang/String;)Ljava/util/List;"),
      chain, env->NewStringUTF("GENERIC"), env->NewStringUTF(host));
  if (env->ExceptionCheck()) {
    jthrowable thrown = env->ExceptionOccurred();
    env->ExceptionClear();
    auto msg = static_cast<jstring>(env->CallObjectMethod(
        thrown, env->GetMethodID(env->FindClass("java/lang/Throwable"),
                                 "getMessage", "()Ljava/lang/String;")));
    if (env->ExceptionCheck())
      env->ExceptionClear();
    if (msg) {
      const char *text = env->GetStringUTFChars(msg, nullptr);
      const bool res = fail(text ? text : "not trusted");
      if (text)
        env->ReleaseStringUTFChars(msg, text);
      return res;
    }
    return fail("not trusted");
  }
  return true;
}

} // namespace

extern "C" int pb_android_initialize(void) {
  jni_frame jni;
  if (!jni.ready)
    return 0;
  const char *files = SDL_GetAndroidInternalStoragePath();
  const char *cache = SDL_GetAndroidCachePath();
  if (!files || !cache)
    return 0;
  std::error_code ec;
  const std::filesystem::path root(files);
  const auto config = root / "config";
  const auto state = root / "state";
  const auto internal_dl = root / "Downloads";
  std::filesystem::create_directories(config, ec);
  std::filesystem::create_directories(state, ec);
  std::filesystem::create_directories(cache, ec);
  std::filesystem::create_directories(internal_dl, ec);
  if (setenv("HOME", files, 1) != 0 ||
      setenv("XDG_CONFIG_HOME", config.c_str(), 1) != 0 ||
      setenv("XDG_STATE_HOME", state.c_str(), 1) != 0 ||
      setenv("XDG_CACHE_HOME", cache, 1) != 0)
    return 0;

  // Prefer app-scoped external storage Downloads directory so downloaded files
  // are visible to Android file managers without legacy storage permissions.
  std::filesystem::path dl_dir = internal_dl;
  if (const char *ext = SDL_GetAndroidExternalStoragePath(); ext && ext[0]) {
    const auto ext_dl = std::filesystem::path(ext) / "Downloads";
    std::filesystem::create_directories(ext_dl, ec);
    if (!ec)
      dl_dir = ext_dl;
  }
  setenv("PB_ANDROID_DOWNLOADS_DIR", dl_dir.c_str(), 1);

  // Extract engine assets (pb_content.pak, icudtl.dat, V8 snapshots) shipped in
  // the APK to app-private storage so libpb_content.so can mmap real files.
  if (jobject assets_activity =
          static_cast<jobject>(SDL_GetAndroidActivity())) {
    const auto assets = prepare_engine_assets(jni.env, assets_activity, root);
    if (!assets.empty())
      setenv("PB_ANDROID_ASSETS_DIR", assets.c_str(), 1);
  }

  // Extract incoming ACTION_VIEW HTTP/HTTPS Intent URL (when opened as default
  // browser or via external app link). Reject non-HTTP(S) schemes cleanly.
  if (jobject activity = static_cast<jobject>(SDL_GetAndroidActivity())) {
    JNIEnv *env = jni.env;
    jclass act_cls = env->GetObjectClass(activity);
    jmethodID get_intent =
        act_cls ? env->GetMethodID(act_cls, "getIntent",
                                   "()Landroid/content/Intent;")
                : nullptr;
    jobject intent =
        get_intent ? env->CallObjectMethod(activity, get_intent) : nullptr;
    if (intent && !env->ExceptionCheck()) {
      jclass intent_cls = env->GetObjectClass(intent);
      jmethodID get_data_str =
          intent_cls ? env->GetMethodID(intent_cls, "getDataString",
                                        "()Ljava/lang/String;")
                     : nullptr;
      auto jurl =
          get_data_str
              ? static_cast<jstring>(env->CallObjectMethod(intent, get_data_str))
              : nullptr;
      if (jurl && !env->ExceptionCheck()) {
        const char *utf = env->GetStringUTFChars(jurl, nullptr);
        if (utf) {
          if (std::strncmp(utf, "https://", 8) == 0 ||
              std::strncmp(utf, "http://", 7) == 0) {
            setenv("PB_ANDROID_LAUNCH_URL", utf, 1);
          }
          env->ReleaseStringUTFChars(jurl, utf);
        }
      }
    }
    if (env->ExceptionCheck())
      env->ExceptionClear();
  }
  return 1;
}

extern "C" int pb_android_trusts(const unsigned char *const *certificates,
                                 const size_t *sizes, size_t count,
                                 const char *host, char *why,
                                 size_t capacity) {
  return std::async(std::launch::async, [=] {
           return verify_android_chain(certificates, sizes, count, host, why,
                                       capacity);
         }).get()
             ? 1
             : 0;
}

extern "C" void *pb_android_java_vm(void) {
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  if (!env)
    return nullptr;
  JavaVM *vm = nullptr;
  if (env->GetJavaVM(&vm) != JNI_OK)
    return nullptr;
  return vm;
}
