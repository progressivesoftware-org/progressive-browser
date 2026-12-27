// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_main_delegate.cc: configures Chromium //content/ startup switches,
// ResourceBundle (pb_content.pak), ContentClient, and external-loop
// BrowserMainRunner initialization for Progressive Browser's ungoogled / FSDG /
// hardened-no-jit profiles across Desktop Linux and Android.
#include "pb_content_embedder.h"

#include <cstdlib>
#include <utility>

#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/memory_mapped_file.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/process/current_process.h"
#include "build/build_config.h"
#include "content/public/common/content_switches.h"
#include "content/public/common/main_function_params.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/resource/resource_scale_factor.h"
#include "ui/gfx/image/image.h"

#if BUILDFLAG(IS_ANDROID)
#include "base/base_paths_android.h"
#endif

namespace pb_content {

// ---- PbContentClient -------------------------------------------------------

PbContentClient::PbContentClient() = default;
PbContentClient::~PbContentClient() = default;

std::u16string PbContentClient::GetLocalizedString(int message_id) {
  if (!ui::ResourceBundle::HasSharedInstance())
    return std::u16string();
  return l10n_util::GetStringUTF16(message_id);
}

std::string_view PbContentClient::GetDataResource(
    int resource_id, ui::ResourceScaleFactor scale_factor) {
  if (!ui::ResourceBundle::HasSharedInstance())
    return std::string_view();
  return ui::ResourceBundle::GetSharedInstance().GetRawDataResourceForScale(
      resource_id, scale_factor);
}

scoped_refptr<base::RefCountedMemory> PbContentClient::GetDataResourceBytes(
    int resource_id) {
  if (!ui::ResourceBundle::HasSharedInstance())
    return nullptr;
  return ui::ResourceBundle::GetSharedInstance().LoadDataResourceBytes(
      resource_id);
}

std::string PbContentClient::GetDataResourceString(int resource_id) {
  if (!ui::ResourceBundle::HasSharedInstance())
    return std::string();
  return ui::ResourceBundle::GetSharedInstance().LoadDataResourceString(
      resource_id);
}

gfx::Image &PbContentClient::GetNativeImageNamed(int resource_id) {
  if (!ui::ResourceBundle::HasSharedInstance()) {
    static base::NoDestructor<gfx::Image> kEmpty;
    return *kEmpty;
  }
  return ui::ResourceBundle::GetSharedInstance().GetNativeImageNamed(
      resource_id);
}

// ---- PbContentMainDelegate -------------------------------------------------

PbContentMainDelegate::PbContentMainDelegate() = default;
PbContentMainDelegate::~PbContentMainDelegate() { ShutdownBrowserRunner(); }

std::optional<int> PbContentMainDelegate::BasicStartupComplete() {
  auto *cmd = base::CommandLine::ForCurrentProcess();

  // Baseline ungoogled privacy & zero-background-traffic hardening.
  cmd->AppendSwitch("disable-background-networking");
  cmd->AppendSwitch("disable-sync");
  cmd->AppendSwitch("disable-component-update");
  cmd->AppendSwitch("disable-domain-reliability");
  cmd->AppendSwitch("disable-breakpad");
  cmd->AppendSwitch("disable-client-side-phishing-detection");
  cmd->AppendSwitch("metrics-recording-only");
  cmd->AppendSwitch("no-first-run");
  cmd->AppendSwitch("no-default-browser-check");

  const pb_engine_policy pol = SnapshotPolicy();
  const bool any_proxy =
      (pol.proxy_mode == 3 && pol.proxy_server[0] != '\0') ||
      (pol.proxy_mode == 4 && pol.proxy_pac_url[0] != '\0') ||
      pol.container_proxy_personal[0] != '\0' ||
      pol.container_proxy_work[0] != '\0' ||
      pol.container_proxy_banking[0] != '\0' ||
      pol.container_proxy_shopping[0] != '\0';
  if (pol.webrtc_disable_non_proxied_udp || (pol.proxy_fail_closed && any_proxy)) {
    cmd->AppendSwitchASCII("force-webrtc-ip-handling-policy",
                           "disable_non_proxied_udp");
  }
  if (pol.proxy_fail_closed && any_proxy) {
    cmd->AppendSwitch("disable-quic");
  }
  std::string disable_feats =
      "BrowsingTopics,InterestGroupStorage,Fledge,PrivacySandboxAdsAPIsOverride,"
      "DeviceBoundSessions,AIPromptAPI,AISummarizationAPI,TranslationAPI,"
      "LanguageDetectionAPI,CompressionDictionaryTransport,"
      "CompressionDictionaryLimitEarlyMatching,BackForwardCache,"
      "CacheControlNoStoreEnterBackForwardCache,NetworkTimeServiceQuerying,"
      "FedCm,FedCmEmbedderInitiatedLogin,EmailVerificationProtocol,"
      "ServiceWorkerAutoPreload,ServiceWorkerBackgroundUpdateForRegisteredStorageKeys,"
      "MaintainConnectionsOnIpv6TempAddrChange,AddAutomaticWithDohFallbackMode,"
      "TLSTrustAnchorIDs,NonMtcTrustAnchorIDs";
  if (pol.block_speculation_prefetch) {
    disable_feats +=
        ",PrefetchUseContentRefactor,Prerender2,SpeculationRulesPrefetchProxy,"
        "Prerender2FallbackPrefetchSpecRules,SearchEnginePreconnect2,"
        "NetworkErrorLogging,Reporting";
  } else {
    cmd->AppendSwitch("pb-allow-speculation-rules");
  }
  cmd->AppendSwitchASCII("disable-features", disable_feats);
  std::string enable_feats =
      "ReduceAcceptLanguage,ReduceAcceptLanguageHTTP,StrictOriginIsolation,"
      "OriginKeyedProcessesByDefault,EnableSchemeBoundCookies,"
      "EnablePortBoundCookies,CookieSameSiteConsidersRedirectChain,"
      "HstsTopLevelNavigationsOnly,SuppressDifferentOriginSubframeJSDialogs,"
      "RestrictAbusePorts,EnforceOneRfc6962CtPolicy,"
      "SplitCacheByIncludeCredentials,SplitCacheByNetworkIsolationKey,"
      "PartitionConnectionsByNetworkIsolationKey,"
      "ClearCrossSiteCrossBrowsingContextGroupWindowName";
  if (pol.block_local_network_access) {
    enable_feats += ",LocalNetworkAccessChecksWebRTC";
  }
  cmd->AppendSwitchASCII("enable-features", enable_feats);
  if (!pol.harden_tls_hsts_altsvc) {
    cmd->AppendSwitch("pb-allow-tls-resumption");
    cmd->AppendSwitch("pb-allow-hsts-persist");
    cmd->AppendSwitch("pb-allow-altsvc");
  }
  // Block 3 & Block 7 Anti-Fingerprinting opt-out switches (enabled by default in Blink).
  if (!pol.fp_resist_fingerprinting || !pol.fp_canvas_noise)
    cmd->AppendSwitch("pb-disable-canvas-noise");
  if (!pol.fp_resist_fingerprinting || !pol.fp_webgl_mask)
    cmd->AppendSwitch("pb-disable-webgl-mask");
  if (!pol.fp_resist_fingerprinting || !pol.fp_audio_noise)
    cmd->AppendSwitch("pb-disable-audio-noise");
  if (!pol.fp_resist_fingerprinting || !pol.fp_cap_hardware)
    cmd->AppendSwitch("pb-disable-hw-cap");
  if (!pol.fp_resist_fingerprinting) {
    cmd->AppendSwitch("pb-disable-ua-ch-mask");
    cmd->AppendSwitch("pb-disable-client-rects-noise");
    cmd->AppendSwitch("pb-disable-screen-mask");
    cmd->AppendSwitch("pb-disable-timer-clamp");
    cmd->AppendSwitch("pb-disable-css-fp-mask");
    cmd->AppendSwitch("pb-disable-storage-quota-mask");
    cmd->AppendSwitch("pb-allow-visited-links");
    cmd->AppendSwitch("pb-disable-media-cap-mask");
    cmd->AppendSwitch("pb-disable-history-clamp");
    cmd->AppendSwitch("pb-allow-local-font-src");
  } else {
    // Also activate ungoogled-chromium's built-in Bromite per-document noise flags.
    cmd->AppendSwitch("fingerprinting-client-rects-noise");
    cmd->AppendSwitch("fingerprinting-canvas-measuretext-noise");
    if (pol.fp_canvas_noise)
      cmd->AppendSwitch("fingerprinting-canvas-image-data-noise");
  }
  // Block 4 Local Privacy, Forensics & Service Workers (#16 - #18).
  if (pol.ephemeral_engine_cache) {
    cmd->AppendSwitch("disable-gpu-shader-disk-cache");
    cmd->AppendSwitchASCII("disk-cache-size", "1");
    cmd->AppendSwitchASCII("media-cache-size", "1");
  }
  if (!pol.sqlite_secure_delete)
    cmd->AppendSwitch("pb-disable-sqlite-secure-delete");
  if (!pol.block_service_workers) {
    cmd->AppendSwitch("pb-allow-service-workers");
    cmd->AppendSwitch("pb-allow-shared-workers");
  }
  // Wave 2 & Wave 3 switches (#26, #34, #41, #43, #45, #50, #52, #55).
  cmd->AppendSwitch("site-per-process");
  cmd->AppendSwitch("disable-crash-reporter");
  if (!pol.block_csp_reports)
    cmd->AppendSwitch("pb-allow-csp-reports");
  if (!pol.block_origin_trials)
    cmd->AppendSwitch("pb-allow-origin-trials");
  if (pol.webrtc_hard_disable)
    cmd->AppendSwitch("pb-disable-webrtc");
  if (pol.disable_ipv6)
    cmd->AppendSwitch("disable-ipv6");
  if (!pol.block_storage_access_api)
    cmd->AppendSwitch("pb-allow-storage-access-api");
  if (!pol.block_clipboard_read)
    cmd->AppendSwitch("pb-allow-clipboard-read");
  // Wave 4 (#59, #61, #63, #65, #66, #67, #68, #70).
  cmd->AppendSwitchASCII("pb-cookie-max-days",
                         std::to_string(pol.cookie_max_days));
  if (pol.fp_spoof_timezone_utc)
    cmd->AppendSwitch("pb-spoof-timezone-utc");
  if (pol.tls_min_1_3)
    cmd->AppendSwitchASCII("ssl-version-min", "tls1.3");
  if (pol.disable_shared_array_buffer)
    cmd->AppendSwitch("pb-disable-shared-array-buffer");
  if (pol.disable_media_preload)
    cmd->AppendSwitch("pb-disable-media-preload");
  if (!pol.block_mixed_forms)
    cmd->AppendSwitch("pb-allow-mixed-forms");
  if (pol.mask_os_window_title)
    cmd->AppendSwitch("pb-disable-dbus-powersave");
  // Wave 5 (#72, #74, #75, #77, #78, #79, #80, #81).
  if (!pol.disallow_cross_site_referrer_relax)
    cmd->AppendSwitch("pb-allow-cross-site-referrer-relax");
  if (pol.disable_disk_code_cache) {
    cmd->AppendSwitch("disable-gpu-shader-disk-cache");
  } else {
    cmd->AppendSwitch("pb-allow-disk-code-cache");
  }
  cmd->AppendSwitchASCII("pb-storage-quota-cap-mb",
                         std::to_string(pol.storage_quota_cap_mb));
  if (!pol.disable_media_capture_stream)
    cmd->AppendSwitch("pb-allow-media-capture-stream");
  if (!pol.disable_pointer_lock)
    cmd->AppendSwitch("pb-allow-pointer-lock");
  if (pol.block_back_hijack_beforeunload) {
    cmd->AppendSwitch("pb-disable-beforeunload");
    cmd->AppendSwitch("disable-beforeunload");
  } else {
    cmd->AppendSwitch("pb-allow-back-hijack");
  }
  if (!pol.force_allow_paste)
    cmd->AppendSwitch("pb-allow-site-block-paste");
  if (pol.force_context_menu)
    cmd->AppendSwitch("pb-force-context-menu");
  if (pol.remote_fonts_mode >= 2)
    cmd->AppendSwitchASCII("pb-remote-fonts", "none");
  else if (pol.remote_fonts_mode == 1)
    cmd->AppendSwitchASCII("pb-remote-fonts", "first-party");
  // Wave 6 (#87, #88, #89, #90, #91, #92, #93, #94, #96, #97).
  if (!pol.disable_ws_deflate)
    cmd->AppendSwitch("pb-allow-ws-deflate");
  if (!pol.strip_pac_url_path)
    cmd->AppendSwitch("pb-allow-pac-full-url");
  if (pol.spoof_navigator_online)
    cmd->AppendSwitch("pb-spoof-online");
  if (!pol.disable_eme)
    cmd->AppendSwitch("pb-allow-eme");
  if (!pol.disable_cookie_store)
    cmd->AppendSwitch("pb-allow-cookie-store");
  if (pol.disable_cross_tab_sync)
    cmd->AppendSwitch("pb-disable-cross-tab-sync");
  if (pol.disable_fullscreen_api)
    cmd->AppendSwitch("pb-disable-fullscreen");
  if (!pol.disable_video_pip)
    cmd->AppendSwitch("pb-allow-video-pip");
  // Block 5 (#19): Global WebGL disable when no per-site allowlist is configured.
  if (pol.webgl_default_disabled && pol.webgl_allowlist[0] == '\0') {
    cmd->AppendSwitch("disable-webgl");
    cmd->AppendSwitch("disable-webgl2");
  }

  std::string js_flags;
#if PB_CONTENT_JITLESS
  // Hardened zero-JIT profile: Ignition interpreter only, zero RWX JIT pages,
  // plus kernel-enforced seccomp W^X (Critique #37 / Vanadium 0234).
  js_flags = "--jitless --no-expose-wasm";
  cmd->AppendSwitch("pb-enforce-wx-seccomp");
#else
  if (pol.disable_wasm_simd_gc)
    js_flags += "--no-wasm-simd --no-wasm-gc";
#endif
  if (pol.v8_max_heap_mb > 0) {
    if (!js_flags.empty())
      js_flags += " ";
    js_flags += "--max-old-space-size=" + std::to_string(pol.v8_max_heap_mb);
  }
  if (!js_flags.empty())
    cmd->AppendSwitchASCII("js-flags", js_flags);

  if (const char *ns = std::getenv("PB_CONTENT_NO_SANDBOX");
      ns && ns[0] == '1') {
    cmd->AppendSwitch("no-sandbox");
    cmd->AppendSwitch("no-zygote");
  }

#if BUILDFLAG(IS_ANDROID)
  // Pure-FOSS NativeActivity APKs default to single-process until
  // ChildProcessService Java bindings are wired; opt out with
  // PB_ANDROID_MULTI_PROCESS=1.
  const char *mp = std::getenv("PB_ANDROID_MULTI_PROCESS");
  if (!mp || mp[0] != '1') {
    cmd->AppendSwitch(switches::kSingleProcess);
  }
#else
  // Desktop Linux direct //content/ runs headless/OSR into skiff's SDL3 window.
  if (!cmd->HasSwitch("ozone-platform")) {
    cmd->AppendSwitchASCII("ozone-platform", "headless");
  }
#endif

  return std::nullopt;
}

void PbContentMainDelegate::InitializeResourceBundle() {
  if (ui::ResourceBundle::HasSharedInstance())
    return;

#if BUILDFLAG(IS_ANDROID)
  // Pure-FOSS native-only APKs carry no Chromium Java classes, so
  // base::android::OpenApkAsset() (JNI into org.chromium.base.ApkAssets) must not
  // be used here: the APK assets are extracted to app-private storage by the
  // Android runtime and announced via PB_ANDROID_ASSETS_DIR.
  base::FilePath pak_path;
  if (const char *assets = std::getenv("PB_ANDROID_ASSETS_DIR");
      assets && assets[0] != '\0') {
    base::FilePath cand = base::FilePath(assets).AppendASCII("pb_content.pak");
    if (base::PathExists(cand))
      pak_path = cand;
  }
  if (pak_path.empty()) {
    base::FilePath app_data;
    if (base::PathService::Get(base::DIR_ANDROID_APP_DATA, &app_data)) {
      base::FilePath cand =
          app_data.AppendASCII("paks").AppendASCII("pb_content.pak");
      if (base::PathExists(cand))
        pak_path = cand;
    }
  }
  if (!pak_path.empty()) {
    ui::ResourceBundle::InitSharedInstanceWithPakPath(pak_path);
  }
#else
  base::FilePath pak_path;
  if (const char *env_pak = std::getenv("PB_CONTENT_PAK");
      env_pak && env_pak[0] != '\0') {
    base::FilePath cand(env_pak);
    if (base::PathExists(cand))
      pak_path = cand;
  }
  if (pak_path.empty()) {
    for (int key : {base::DIR_MODULE, base::DIR_ASSETS, base::DIR_EXE}) {
      base::FilePath dir;
      if (base::PathService::Get(key, &dir)) {
        base::FilePath cand = dir.AppendASCII("pb_content.pak");
        if (base::PathExists(cand)) {
          pak_path = cand;
          break;
        }
      }
    }
  }
  if (!pak_path.empty()) {
    ui::ResourceBundle::InitSharedInstanceWithPakPath(pak_path);
  }
#endif
}

void PbContentMainDelegate::PreSandboxStartup() {
  InitializeResourceBundle();
}

std::variant<int, content::MainFunctionParams>
PbContentMainDelegate::RunProcess(
    const std::string &process_type,
    content::MainFunctionParams main_function_params) {
  // Child processes (renderer, gpu-process, utility, zygote) run Chromium's
  // standard subprocess loop.
  if (!process_type.empty()) {
    return std::move(main_function_params);
  }

  base::CurrentProcess::GetInstance().SetProcessType(
      base::CurrentProcessType::PROCESS_BROWSER);

  // External-loop browser embedding (matching Chromium ContentShell/CEF):
  // initialize BrowserMainRunner (BrowserThread::UI/IO, NetworkService, Viz)
  // and return 0 so skiff/SDL3 drives UI ticks via pb_engine_pump().
  browser_runner_ = content::BrowserMainRunner::Create();
  const int init_exit_code =
      browser_runner_->Initialize(std::move(main_function_params));
  if (init_exit_code >= 0) {
    browser_runner_.reset();
    return init_exit_code;
  }
  return 0;
}

content::ContentClient *PbContentMainDelegate::CreateContentClient() {
  if (!content_client_) {
    content_client_ = std::make_unique<PbContentClient>();
  }
  return content_client_.get();
}

content::ContentBrowserClient *
PbContentMainDelegate::CreateContentBrowserClient() {
  if (!browser_client_) {
    browser_client_ = std::make_unique<PbContentBrowserClient>();
  }
  return browser_client_.get();
}

void PbContentMainDelegate::ShutdownBrowserRunner() {
  if (browser_runner_) {
    browser_runner_->Shutdown();
    browser_runner_.reset();
  }
}

} // namespace pb_content
