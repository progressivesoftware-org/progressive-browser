// SPDX-License-Identifier: AGPL-3.0-only
// cef_capi.c: pure C11 Chromium Embedded Framework (CEF 150) off-screen
// rendering backend implementing pb_engine_capi.h with zero C++ ABI coupling.
#define _POSIX_C_SOURCE 200809L

#include "pb_engine_capi.h"
#include "pb_features.h"
#include "pb_filter_list.h"
#include "pb_image_filter.h"
#include "pb_librejs.h"
#include "pb_net_guard.h"
#include "pb_page_inject.h"
#include "pb_sha256.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "include/capi/cef_app_capi.h"
#include "include/capi/cef_browser_capi.h"
#include "include/capi/cef_callback_capi.h"
#include "include/capi/cef_client_capi.h"
#include "include/capi/cef_command_line_capi.h"
#include "include/capi/cef_context_menu_handler_capi.h"
#include "include/capi/cef_cookie_capi.h"
#include "include/capi/cef_display_handler_capi.h"
#include "include/capi/cef_download_handler_capi.h"
#include "include/capi/cef_download_item_capi.h"
#include "include/capi/cef_find_handler_capi.h"
#include "include/capi/cef_frame_capi.h"
#include "include/capi/cef_image_capi.h"
#include "include/capi/cef_life_span_handler_capi.h"
#include "include/capi/cef_load_handler_capi.h"
#include "include/capi/cef_navigation_entry_capi.h"
#include "include/capi/cef_origin_whitelist_capi.h"
#include "include/capi/cef_preference_capi.h"
#include "include/capi/cef_process_message_capi.h"
#include "include/capi/cef_render_handler_capi.h"
#include "include/capi/cef_render_process_handler_capi.h"
#include "include/capi/cef_request_capi.h"
#include "include/capi/cef_request_context_capi.h"
#include "include/capi/cef_request_handler_capi.h"
#include "include/capi/cef_resource_handler_capi.h"
#include "include/capi/cef_resource_request_handler_capi.h"
#include "include/capi/cef_response_capi.h"
#include "include/capi/cef_response_filter_capi.h"
#include "include/capi/cef_scheme_capi.h"
#include "include/capi/cef_ssl_status_capi.h"
#include "include/capi/cef_task_capi.h"
#include "include/capi/cef_v8_capi.h"
#include "include/capi/cef_values_capi.h"
#include "include/capi/cef_x509_certificate_capi.h"
#include "include/cef_api_hash.h"
#include "include/cef_version.h"

static int g_initialized = 0;
static int g_software_mode = 0;
static int g_persistent_profile = 0;
static char g_root_cache_dir[PATH_MAX] = "";
static char g_engine_root_dir[PATH_MAX + 16] = "";

#define PB_MAX_CONTAINERS 4
static const char *const g_container_names[PB_MAX_CONTAINERS] = {
    "personal", "work", "banking", "shopping"};
static cef_request_context_t *g_container_ctx[PB_MAX_CONTAINERS] = {NULL};

#define PB_MAX_DOWNLOADS 16
static pthread_mutex_t g_downloads_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_engine_download_info g_downloads[PB_MAX_DOWNLOADS];
static int g_download_count = 0;

static pthread_mutex_t g_policy_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_engine_policy g_policy = {
    .tracking_protection = 1,
    .block_tracking_content = 1,
    .https_only = 0,
    .send_dnt = 1,
    .send_gpc = 1,
    .trim_referer = 1,
    .block_third_party_cookies = 1,
    .block_hyperlink_auditing = 1,
    .javascript_enabled = 1,
    .webrtc_disable_non_proxied_udp = 1,
    .block_popups = 1,
    .downloads_always_ask = 0,
    .downloads_dir = "~/Downloads",
    .default_font_family = "Sans-serif",
    .default_font_size = 16,
    .font_serif = "DejaVu Serif",
    .font_sans = "DejaVu Sans",
    .font_monospace = "DejaVu Sans Mono",
    .font_monospace_size = 13,
    .font_min_size = 0,
    .accept_languages = "en-US,en",
    .spellcheck_enabled = 1,
    .caret_browsing = 0,
    .smooth_scroll = 1,
    .proxy_mode = 0,
    .proxy_server = "",
    .proxy_pac_url = "",
    .proxy_bypass_list = ".local, 192.168.0.0/16",
    .doh_mode = 1,
    .doh_template = "https://dns.mullvad.net/dns-query",
    .perm_geolocation = 3,
    .perm_camera = 3,
    .perm_microphone = 3,
    .perm_notifications = 2,
    .perm_autoplay = 1,
    .perm_clipboard = 3,
    .isolate_nss_certdb = 1,
    .fp_resist_fingerprinting = 1,
    .fp_canvas_noise = 1,
    .fp_webgl_mask = 1,
    .fp_audio_noise = 1,
    .fp_cap_hardware = 1,
    .fp_spoof_timezone_utc = 0,
    .image_block_all = 0,
    .image_block_webp = 0,
    .image_block_avif = 0,
    .image_block_gif = 0,
    .image_block_svg = 0,
    .image_block_png = 0,
    .image_block_jpeg = 0,
    .image_block_bmp_ico = 0,
    .image_filter_strip_accept = 1,
    .image_blocked_extensions = "",
    .block_local_network_access = 1,
    .block_speculation_prefetch = 1,
    .harden_tls_hsts_altsvc = 1,
    .proxy_fail_closed = 1,
    .strip_tracking_params = 1,
    .block_bounce_tracking = 1,
    .container_proxy_personal = "",
    .container_proxy_work = "",
    .container_proxy_banking = "",
    .container_proxy_shopping = "",
    .ephemeral_engine_cache = 0,
    .sqlite_secure_delete = 1,
    .block_service_workers = 1,
    .jit_default_disabled = 0,
    .webgl_default_disabled = 0,
    .jit_allowlist = "",
    .webgl_allowlist = "",
    .matrix_firewall_enabled = 0,
    .matrix_block_mask = PB_MATRIX_DEFAULT_MASK,
    .matrix_allowlist = "",
    .freeze_background_tabs = 1,
    .block_compression_dict = 1,
    .strip_auth_on_redirect = 1,
    .block_csp_reports = 1,
    .block_origin_trials = 1,
    .block_external_protocols = 1,
    .block_mixed_content = 1,
    .offline_mode = 0,
    .container_auto_purge = 0,
    .force_nosniff = 1,
    .webrtc_hard_disable = 0,
    .disable_ipv6 = 0,
    .block_dns_rebinding = 1,
    .block_storage_access_api = 1,
    .block_clipboard_read = 1,
    .strip_3p_etag = 1,
    .enforce_coop_same_origin = 0,
    .block_url_credentials = 1,
    .tls_min_1_3 = 0,
    .cookie_max_days = 7,
    .disable_shared_array_buffer = 1,
    .disable_wasm_simd_gc = 0,
    .disable_media_preload = 1,
    .block_mixed_forms = 1,
    .mask_os_window_title = 1,
    .v8_max_heap_mb = 1024,
    .disallow_cross_site_referrer_relax = 1,
    .disable_disk_code_cache = 1,
    .storage_quota_cap_mb = 512,
    .disable_media_capture_stream = 1,
    .disable_pointer_lock = 1,
    .block_back_hijack_beforeunload = 1,
    .force_allow_paste = 1,
    .force_context_menu = 0,
    .remote_fonts_mode = 1,
    .inject_upgrade_insecure_requests = 1,
    .inject_baseline_csp = 1,
    .strip_http_link_preload = 1,
    .disable_ws_deflate = 1,
    .strip_pac_url_path = 1,
    .spoof_navigator_online = 1,
    .disable_eme = 1,
    .disable_cookie_store = 1,
    .disable_cross_tab_sync = 0,
    .disable_fullscreen_api = 0,
    .disable_video_pip = 1,
    .profile_key_file = "",
};

static pb_engine_policy snapshot_policy(void) {
  pb_engine_policy copy;
  pthread_mutex_lock(&g_policy_mu);
  copy = g_policy;
  pthread_mutex_unlock(&g_policy_mu);
  return copy;
}

static int extract_url_host(const char *url, char *out, size_t out_size) {
  if (!url || !out || out_size == 0)
    return 0;
  out[0] = '\0';
  const char *sep = strstr(url, "://");
  const char *start = sep ? (sep + 3) : url;
  size_t len = 0;
  while (start[len] != '\0' && start[len] != '/' && start[len] != '?' &&
         start[len] != '#' && start[len] != ':') {
    char c = start[len];
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    if (len + 1 < out_size)
      out[len] = c;
    ++len;
  }
  out[len < out_size ? len : (out_size - 1)] = '\0';
  return out[0] != '\0';
}

static int host_matches_suffix(const char *host, const char *suffix) {
  size_t hlen = strlen(host);
  size_t slen = strlen(suffix);
  if (hlen < slen)
    return 0;
  if (strcmp(host + (hlen - slen), suffix) != 0)
    return 0;
  return hlen == slen || host[hlen - slen - 1] == '.';
}

static int is_tracker_url(const char *url, int level) {
  return pb_net_is_tracker_url(url, level);
}

// ---- helpers ---------------------------------------------------------------

static void set_cef_string(cef_string_t *dst, const char *utf8) {
  memset(dst, 0, sizeof(*dst));
  if (utf8 && utf8[0] != '\0')
    cef_string_from_utf8(utf8, strlen(utf8), dst);
}

static void copy_cef_string_to_buf(const cef_string_t *src, char *dst,
                                   size_t dst_size) {
  if (!dst || dst_size == 0)
    return;
  dst[0] = '\0';
  if (!src || !src->str || src->length == 0)
    return;
  cef_string_utf8_t utf8 = {0};
  if (cef_string_to_utf8(src->str, src->length, &utf8) && utf8.str) {
    size_t n = utf8.length < dst_size - 1 ? utf8.length : dst_size - 1;
    memcpy(dst, utf8.str, n);
    dst[n] = '\0';
  }
  cef_string_utf8_clear(&utf8);
}

static void append_switch(cef_command_line_t *cmd, const char *name) {
  cef_string_t s = {0};
  set_cef_string(&s, name);
  cmd->append_switch(cmd, &s);
  cef_string_clear(&s);
}

static void append_switch_value(cef_command_line_t *cmd, const char *name,
                                const char *value) {
  cef_string_t k = {0}, v = {0};
  set_cef_string(&k, name);
  set_cef_string(&v, value);
  cmd->append_switch_with_value(cmd, &k, &v);
  cef_string_clear(&k);
  cef_string_clear(&v);
}

static int resolve_exe_dir(char *exe_path, size_t exe_size, char *dir_path,
                           size_t dir_size) {
  ssize_t len = readlink("/proc/self/exe", exe_path, exe_size - 1);
  if (len <= 0)
    return 0;
  exe_path[len] = '\0';
  const char *slash = strrchr(exe_path, '/');
  if (!slash)
    return 0;
  size_t dlen = (size_t)(slash - exe_path);
  if (dlen >= dir_size)
    return 0;
  memcpy(dir_path, exe_path, dlen);
  dir_path[dlen] = '\0';
  return 1;
}

// ---- cef_app_t (static singleton) ------------------------------------------

typedef struct pb_cef_app {
  cef_app_t app;
} pb_cef_app;

static void CEF_CALLBACK app_add_ref(cef_base_ref_counted_t *self) {
  (void)self;
}
static int CEF_CALLBACK app_release(cef_base_ref_counted_t *self) {
  (void)self;
  return 0;
}
static int CEF_CALLBACK app_has_one_ref(cef_base_ref_counted_t *self) {
  (void)self;
  return 1;
}
static int CEF_CALLBACK app_has_at_least_one_ref(cef_base_ref_counted_t *self) {
  (void)self;
  return 1;
}

static void CEF_CALLBACK app_on_before_command_line(
    cef_app_t *self, const cef_string_t *process_type,
    cef_command_line_t *command_line) {
  (void)self;
  (void)process_type;
  if (!command_line)
    return;
  // Privacy & OS-autonomy baseline switches:
  // - Suppress unsolicited Google background traffic.
  // - Never query external OS keyrings (KWallet, GNOME Keyring, Secret Portal)
  //   so profiles remain self-contained and portable like Firefox.
  // - Suppress MPRIS / MediaSession D-Bus leakage of open tab titles.
  append_switch(command_line, "disable-background-networking");
  append_switch(command_line, "disable-component-update");
  append_switch(command_line, "disable-domain-reliability");
  append_switch(command_line, "disable-sync");
  append_switch(command_line, "metrics-recording-only");
  append_switch(command_line, "no-first-run");
  append_switch(command_line, "no-pings");
  append_switch(command_line, "disable-dev-shm-usage");
  append_switch(command_line, "disable-speech-api");
  append_switch_value(command_line, "password-store", "basic");
  append_switch(command_line, "use-mock-keychain");
  // Cromite-grade anti-fingerprinting switches (read by Stage 1b Blink patches
  // 0106/0107; enabled by default and disabled only on explicit opt-out).
  pb_engine_policy pol = snapshot_policy();
  if (!pol.fp_resist_fingerprinting || !pol.fp_canvas_noise)
    append_switch(command_line, "pb-disable-canvas-noise");
  if (!pol.fp_resist_fingerprinting || !pol.fp_webgl_mask)
    append_switch(command_line, "pb-disable-webgl-mask");
  if (!pol.fp_resist_fingerprinting || !pol.fp_audio_noise)
    append_switch(command_line, "pb-disable-audio-noise");
  if (!pol.fp_resist_fingerprinting || !pol.fp_cap_hardware)
    append_switch(command_line, "pb-disable-hw-cap");
  // Block 3 Chromium Critique deep anti-fingerprinting switches (#10 - #15).
  if (!pol.fp_resist_fingerprinting) {
    append_switch(command_line, "pb-disable-ua-ch-mask");
    append_switch(command_line, "pb-disable-client-rects-noise");
    append_switch(command_line, "pb-disable-screen-mask");
    append_switch(command_line, "pb-disable-timer-clamp");
    append_switch(command_line, "pb-disable-css-fp-mask");
    append_switch(command_line, "pb-disable-storage-quota-mask");
    append_switch(command_line, "pb-allow-visited-links");
    append_switch(command_line, "pb-disable-media-cap-mask");
    append_switch(command_line, "pb-disable-history-clamp");
    append_switch(command_line, "pb-allow-local-font-src");
  }
  // Block 1 Chromium Critique hardening switches (#2, #3, #4).
  if (!pol.block_speculation_prefetch)
    append_switch(command_line, "pb-allow-speculation-rules");
  if (!pol.harden_tls_hsts_altsvc) {
    append_switch(command_line, "pb-allow-tls-resumption");
    append_switch(command_line, "pb-allow-hsts-persist");
    append_switch(command_line, "pb-allow-altsvc");
  }
  // Block 4 Local Privacy, Forensics & Service Workers switches (#16 - #18).
  if (pol.ephemeral_engine_cache) {
    append_switch(command_line, "disable-gpu-shader-disk-cache");
    append_switch_value(command_line, "disk-cache-size", "1");
    append_switch_value(command_line, "media-cache-size", "1");
  }
  if (!pol.sqlite_secure_delete)
    append_switch(command_line, "pb-disable-sqlite-secure-delete");
  if (!pol.block_service_workers) {
    append_switch(command_line, "pb-allow-service-workers");
    append_switch(command_line, "pb-allow-shared-workers");
  }
  if (!pol.block_csp_reports)
    append_switch(command_line, "pb-allow-csp-reports");
  if (!pol.block_origin_trials)
    append_switch(command_line, "pb-allow-origin-trials");
  // Wave 3 (#41, #43, #45, #50, #52, #55).
  append_switch(command_line, "site-per-process");
  append_switch(command_line, "disable-crash-reporter");
  if (pol.webrtc_hard_disable)
    append_switch(command_line, "pb-disable-webrtc");
  if (pol.disable_ipv6)
    append_switch(command_line, "disable-ipv6");
  if (!pol.block_storage_access_api)
    append_switch(command_line, "pb-allow-storage-access-api");
  if (!pol.block_clipboard_read)
    append_switch(command_line, "pb-allow-clipboard-read");
  // Wave 4 (#59, #61, #63, #65, #66, #67, #68, #70).
  {
    char days_buf[16] = "";
    snprintf(days_buf, sizeof(days_buf), "%d", pol.cookie_max_days);
    append_switch_value(command_line, "pb-cookie-max-days", days_buf);
  }
  if (pol.fp_spoof_timezone_utc)
    append_switch(command_line, "pb-spoof-timezone-utc");
  if (pol.tls_min_1_3)
    append_switch_value(command_line, "ssl-version-min", "tls1.3");
  if (pol.disable_shared_array_buffer)
    append_switch(command_line, "pb-disable-shared-array-buffer");
  if (pol.disable_media_preload)
    append_switch(command_line, "pb-disable-media-preload");
  if (!pol.block_mixed_forms)
    append_switch(command_line, "pb-allow-mixed-forms");
  if (pol.mask_os_window_title)
    append_switch(command_line, "pb-disable-dbus-powersave");
  // Wave 5 (#72, #74, #75, #77, #78, #79, #80, #81).
  if (!pol.disallow_cross_site_referrer_relax)
    append_switch(command_line, "pb-allow-cross-site-referrer-relax");
  if (pol.disable_disk_code_cache) {
    append_switch(command_line, "disable-gpu-shader-disk-cache");
  } else {
    append_switch(command_line, "pb-allow-disk-code-cache");
  }
  {
    char cap_buf[16] = "";
    snprintf(cap_buf, sizeof(cap_buf), "%d", pol.storage_quota_cap_mb);
    append_switch_value(command_line, "pb-storage-quota-cap-mb", cap_buf);
  }
  if (!pol.disable_media_capture_stream)
    append_switch(command_line, "pb-allow-media-capture-stream");
  if (!pol.disable_pointer_lock)
    append_switch(command_line, "pb-allow-pointer-lock");
  if (pol.block_back_hijack_beforeunload) {
    append_switch(command_line, "pb-disable-beforeunload");
    append_switch(command_line, "disable-beforeunload");
  } else {
    append_switch(command_line, "pb-allow-back-hijack");
  }
  if (!pol.force_allow_paste)
    append_switch(command_line, "pb-allow-site-block-paste");
  if (pol.force_context_menu)
    append_switch(command_line, "pb-force-context-menu");
  if (pol.remote_fonts_mode >= 2)
    append_switch_value(command_line, "pb-remote-fonts", "none");
  else if (pol.remote_fonts_mode == 1)
    append_switch_value(command_line, "pb-remote-fonts", "first-party");
  // Wave 6 (#87, #88, #89, #90, #91, #92, #93, #94, #96, #97).
  if (!pol.disable_ws_deflate)
    append_switch(command_line, "pb-allow-ws-deflate");
  if (!pol.strip_pac_url_path)
    append_switch(command_line, "pb-allow-pac-full-url");
  if (pol.spoof_navigator_online)
    append_switch(command_line, "pb-spoof-online");
  if (!pol.disable_eme)
    append_switch(command_line, "pb-allow-eme");
  if (!pol.disable_cookie_store)
    append_switch(command_line, "pb-allow-cookie-store");
  if (pol.disable_cross_tab_sync)
    append_switch(command_line, "pb-disable-cross-tab-sync");
  if (pol.disable_fullscreen_api)
    append_switch(command_line, "pb-disable-fullscreen");
  if (!pol.disable_video_pip)
    append_switch(command_line, "pb-allow-video-pip");
  if (pol.fp_resist_fingerprinting) {
    append_switch(command_line, "fingerprinting-client-rects-noise");
    append_switch(command_line, "fingerprinting-canvas-measuretext-noise");
    if (pol.fp_canvas_noise)
      append_switch(command_line, "fingerprinting-canvas-image-data-noise");
  }
  // Block 5 (#19) & Wave 4 (#65, #70): Compose V8 --js-flags cleanly.
  {
    char js_flags[256] = "";
    if (pol.jit_default_disabled && pol.jit_allowlist[0] == '\0')
      snprintf(js_flags, sizeof(js_flags), "--jitless --no-expose-wasm");
    else if (pol.disable_wasm_simd_gc)
      snprintf(js_flags, sizeof(js_flags), "--no-wasm-simd --no-wasm-gc");
    if (pol.v8_max_heap_mb > 0) {
      size_t cur = strlen(js_flags);
      snprintf(js_flags + cur, sizeof(js_flags) - cur, "%s--max-old-space-size=%d",
               cur > 0 ? " " : "", pol.v8_max_heap_mb);
    }
    if (js_flags[0] != '\0')
      append_switch_value(command_line, "js-flags", js_flags);
  }
  if (pol.webgl_default_disabled && pol.webgl_allowlist[0] == '\0') {
    append_switch(command_line, "disable-webgl");
    append_switch(command_line, "disable-webgl2");
  }
  const int any_proxy =
      pb_net_has_active_proxy(&pol, NULL) ||
      pol.container_proxy_personal[0] != '\0' ||
      pol.container_proxy_work[0] != '\0' ||
      pol.container_proxy_banking[0] != '\0' ||
      pol.container_proxy_shopping[0] != '\0';
  if (pol.proxy_fail_closed && any_proxy)
    append_switch(command_line, "disable-quic");
  char dis_feats[1536] = "";
  snprintf(dis_feats, sizeof(dis_feats),
           "%sHardwareMediaKeyHandling,MediaSessionService,"
           "GlobalMediaControls,UseSecretPortal,"
           "BrowsingTopics,InterestGroupStorage,Fledge,"
           "PrivacySandboxAdsAPIsOverride,DeviceBoundSessions,"
           "AIPromptAPI,AISummarizationAPI,TranslationAPI,"
           "LanguageDetectionAPI,CompressionDictionaryTransport,"
           "CompressionDictionaryLimitEarlyMatching,BackForwardCache,"
           "CacheControlNoStoreEnterBackForwardCache,NetworkTimeServiceQuerying,"
           "FedCm,FedCmEmbedderInitiatedLogin,EmailVerificationProtocol,"
           "ServiceWorkerAutoPreload,"
           "ServiceWorkerBackgroundUpdateForRegisteredStorageKeys,"
           "MaintainConnectionsOnIpv6TempAddrChange,"
           "AddAutomaticWithDohFallbackMode,TLSTrustAnchorIDs,"
           "NonMtcTrustAnchorIDs%s",
           getenv("WAYLAND_DISPLAY") != NULL ? "Vulkan," : "",
           pol.block_speculation_prefetch
               ? ",PrefetchUseContentRefactor,Prerender2,"
                 "SpeculationRulesPrefetchProxy,"
                 "Prerender2FallbackPrefetchSpecRules,"
                 "SearchEnginePreconnect2,NetworkErrorLogging,Reporting"
               : "");
  if (getenv("WAYLAND_DISPLAY") != NULL)
    append_switch(command_line, "disable-vulkan");
  append_switch_value(command_line, "disable-features", dis_feats);
  char en_feats[768] = "";
  snprintf(en_feats, sizeof(en_feats),
           "ReduceAcceptLanguage,ReduceAcceptLanguageHTTP,StrictOriginIsolation,"
           "OriginKeyedProcessesByDefault,EnableSchemeBoundCookies,"
           "EnablePortBoundCookies,CookieSameSiteConsidersRedirectChain,"
           "HstsTopLevelNavigationsOnly,SuppressDifferentOriginSubframeJSDialogs,"
           "RestrictAbusePorts,EnforceOneRfc6962CtPolicy,"
           "SplitCacheByIncludeCredentials,SplitCacheByNetworkIsolationKey,"
           "PartitionConnectionsByNetworkIsolationKey,"
           "ClearCrossSiteCrossBrowsingContextGroupWindowName%s",
           pol.block_local_network_access ? ",LocalNetworkAccessChecksWebRTC"
                                          : "");
  append_switch_value(command_line, "enable-features", en_feats);
  if (g_software_mode) {
    append_switch(command_line, "disable-gpu");
    append_switch(command_line, "disable-gpu-compositing");
  }
#if !PB_ENABLE_JS
  append_switch_value(command_line, "js-flags", "--jitless");
#endif
  command_line->base.release(&command_line->base);
}

#if PB_ENABLE_EXTENSIONS
// Forward declarations for PB-GeckoExt Firefox WebExtension runtime (pb_ext_cef.h).
static cef_render_process_handler_t *pb_ext_get_render_process_handler(void);
static cef_scheme_handler_factory_t *pb_ext_get_scheme_factory(void);
static void pb_ext_register_live_tab(pb_engine_tab *tab);
static void pb_ext_unregister_live_tab(pb_engine_tab *tab);
static void pb_ext_inject_for_frame(cef_frame_t *frame, int is_start);
static void pb_ext_notify_tab_load(pb_engine_tab *tab, const char *url,
                                   int complete);
static int pb_ext_handle_ipc(cef_browser_t *browser, cef_frame_t *frame,
                             cef_process_message_t *message);
static cef_return_value_t pb_ext_intercept_resource_load(
    pb_engine_tab *tab, cef_request_t *request, cef_callback_t *callback,
    const char *url_buf, cef_resource_type_t rtype);
static void pb_ext_on_resource_response(pb_engine_tab *tab,
                                        cef_request_t *request,
                                        cef_response_t *response);
static cef_response_filter_t *
pb_ext_get_stream_filter(cef_request_t *request, cef_response_t *response);
static void pb_ext_on_resource_load_complete(pb_engine_tab *tab,
                                             cef_request_t *request,
                                             cef_response_t *response,
                                             cef_urlrequest_status_t status);
static void pb_ext_reg_init_root(const char *profile_dir);
static void pb_ext_start_all_bg_hosts(void);
static void pb_ext_shutdown_all(void);
#else
static cef_render_process_handler_t *pb_ext_get_render_process_handler(void) { return NULL; }
static cef_scheme_handler_factory_t *pb_ext_get_scheme_factory(void) { return NULL; }
static void pb_ext_register_live_tab(pb_engine_tab *tab) { (void)tab; }
static void pb_ext_unregister_live_tab(pb_engine_tab *tab) { (void)tab; }
static void pb_ext_inject_for_frame(cef_frame_t *frame, int is_start) { (void)frame; (void)is_start; }
static void pb_ext_notify_tab_load(pb_engine_tab *tab, const char *url, int complete) { (void)tab; (void)url; (void)complete; }
static int pb_ext_handle_ipc(cef_browser_t *browser, cef_frame_t *frame, cef_process_message_t *message) { (void)browser; (void)frame; (void)message; return 0; }
static cef_return_value_t pb_ext_intercept_resource_load(pb_engine_tab *tab, cef_request_t *request, cef_callback_t *callback, const char *url_buf, cef_resource_type_t rtype) { (void)tab; (void)request; (void)callback; (void)url_buf; (void)rtype; return RV_CONTINUE; }
static void pb_ext_on_resource_response(pb_engine_tab *tab, cef_request_t *request, cef_response_t *response) { (void)tab; (void)request; (void)response; }
static cef_response_filter_t *pb_ext_get_stream_filter(cef_request_t *request, cef_response_t *response) { (void)request; (void)response; return NULL; }
static void pb_ext_on_resource_load_complete(pb_engine_tab *tab, cef_request_t *request, cef_response_t *response, cef_urlrequest_status_t status) { (void)tab; (void)request; (void)response; (void)status; }
static void pb_ext_reg_init_root(const char *profile_dir) { (void)profile_dir; }
static void pb_ext_start_all_bg_hosts(void) {}
static void pb_ext_shutdown_all(void) {}
#endif

static void CEF_CALLBACK app_on_register_custom_schemes(
    cef_app_t *self, cef_scheme_registrar_t *registrar) {
  (void)self;
  if (!registrar)
    return;
  cef_string_t s = {0};
  set_cef_string(&s, "moz-extension");
  registrar->add_custom_scheme(
      registrar, &s,
      CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
          CEF_SCHEME_OPTION_CORS_ENABLED | CEF_SCHEME_OPTION_FETCH_ENABLED |
          CEF_SCHEME_OPTION_CSP_BYPASSING);
  cef_string_clear(&s);
}

static cef_render_process_handler_t *CEF_CALLBACK
app_get_render_process_handler(cef_app_t *self) {
  (void)self;
  return pb_ext_get_render_process_handler();
}

static pb_cef_app g_app = {0};

static void init_app_singleton(void) {
  memset(&g_app, 0, sizeof(g_app));
  g_app.app.base.size = sizeof(cef_app_t);
  g_app.app.base.add_ref = app_add_ref;
  g_app.app.base.release = app_release;
  g_app.app.base.has_one_ref = app_has_one_ref;
  g_app.app.base.has_at_least_one_ref = app_has_at_least_one_ref;
  g_app.app.on_before_command_line_processing = app_on_before_command_line;
  g_app.app.on_register_custom_schemes = app_on_register_custom_schemes;
  g_app.app.get_render_process_handler = app_get_render_process_handler;
}

// ---- ref-counted tab & CEF client handlers ---------------------------------

typedef struct pb_client_wrap {
  cef_client_t base;
  pb_engine_tab *owner;
} pb_client_wrap;

typedef struct pb_render_wrap {
  cef_render_handler_t base;
  pb_engine_tab *owner;
} pb_render_wrap;

typedef struct pb_display_wrap {
  cef_display_handler_t base;
  pb_engine_tab *owner;
} pb_display_wrap;

typedef struct pb_load_wrap {
  cef_load_handler_t base;
  pb_engine_tab *owner;
} pb_load_wrap;

typedef struct pb_lifespan_wrap {
  cef_life_span_handler_t base;
  pb_engine_tab *owner;
} pb_lifespan_wrap;

typedef struct pb_find_wrap {
  cef_find_handler_t base;
  pb_engine_tab *owner;
} pb_find_wrap;

typedef struct pb_ctxmenu_wrap {
  cef_context_menu_handler_t base;
  pb_engine_tab *owner;
} pb_ctxmenu_wrap;

typedef struct pb_download_wrap {
  cef_download_handler_t base;
  pb_engine_tab *owner;
} pb_download_wrap;

typedef struct pb_req_wrap {
  cef_request_handler_t base;
  pb_engine_tab *owner;
} pb_req_wrap;

typedef struct pb_resreq_wrap {
  cef_resource_request_handler_t base;
  pb_engine_tab *owner;
} pb_resreq_wrap;

struct pb_engine_tab {
  atomic_int ref_count;
  pthread_mutex_t mu;

  pb_client_wrap client;
  pb_render_wrap render;
  pb_display_wrap display;
  pb_load_wrap load;
  pb_lifespan_wrap lifespan;
  pb_find_wrap find_handler;
  pb_ctxmenu_wrap ctxmenu;
  pb_download_wrap download_handler;
  pb_req_wrap req_handler;
  pb_resreq_wrap resreq_handler;

  cef_browser_t *browser;
  int view_w;
  int view_h;
  uint32_t mouse_buttons;

  uint8_t *rgba;
  size_t rgba_cap;
  uint8_t *favicon_rgba;
  size_t favicon_cap;
  char last_favicon_url[2048];
  pb_engine_tab_state state;
};

static void tab_add_ref(pb_engine_tab *tab) {
  atomic_fetch_add_explicit(&tab->ref_count, 1, memory_order_relaxed);
}

static int tab_release(pb_engine_tab *tab) {
  if (atomic_fetch_sub_explicit(&tab->ref_count, 1, memory_order_acq_rel) == 1) {
    pthread_mutex_destroy(&tab->mu);
    free(tab->rgba);
    free(tab->favicon_rgba);
    free(tab);
    return 1;
  }
  return 0;
}

static int tab_has_one_ref(pb_engine_tab *tab) {
  return atomic_load_explicit(&tab->ref_count, memory_order_acquire) == 1;
}

static int tab_has_at_least_one_ref(pb_engine_tab *tab) {
  return atomic_load_explicit(&tab->ref_count, memory_order_acquire) >= 1;
}

#define DEFINE_WRAP_REFS(prefix, wrap_type)                                    \
  static void CEF_CALLBACK prefix##_add_ref(cef_base_ref_counted_t *self) {    \
    tab_add_ref(((wrap_type *)self)->owner);                                   \
  }                                                                            \
  static int CEF_CALLBACK prefix##_release(cef_base_ref_counted_t *self) {     \
    return tab_release(((wrap_type *)self)->owner);                            \
  }                                                                            \
  static int CEF_CALLBACK prefix##_has_one(cef_base_ref_counted_t *self) {     \
    return tab_has_one_ref(((wrap_type *)self)->owner);                        \
  }                                                                            \
  static int CEF_CALLBACK prefix##_has_any(cef_base_ref_counted_t *self) {     \
    return tab_has_at_least_one_ref(((wrap_type *)self)->owner);               \
  }

DEFINE_WRAP_REFS(client, pb_client_wrap)
DEFINE_WRAP_REFS(render, pb_render_wrap)
DEFINE_WRAP_REFS(display, pb_display_wrap)
DEFINE_WRAP_REFS(load, pb_load_wrap)
DEFINE_WRAP_REFS(lifespan, pb_lifespan_wrap)
DEFINE_WRAP_REFS(findh, pb_find_wrap)
DEFINE_WRAP_REFS(ctxmenu, pb_ctxmenu_wrap)
DEFINE_WRAP_REFS(downloadh, pb_download_wrap)
DEFINE_WRAP_REFS(reqh, pb_req_wrap)
DEFINE_WRAP_REFS(resreq, pb_resreq_wrap)

// ---- favicon download callback ---------------------------------------------

typedef struct pb_favicon_cb {
  cef_download_image_callback_t base;
  atomic_int ref_count;
  pb_engine_tab *owner;
} pb_favicon_cb;

static void CEF_CALLBACK favcb_add_ref(cef_base_ref_counted_t *self) {
  pb_favicon_cb *cb = (pb_favicon_cb *)self;
  atomic_fetch_add_explicit(&cb->ref_count, 1, memory_order_relaxed);
}

static int CEF_CALLBACK favcb_release(cef_base_ref_counted_t *self) {
  pb_favicon_cb *cb = (pb_favicon_cb *)self;
  if (atomic_fetch_sub_explicit(&cb->ref_count, 1, memory_order_acq_rel) == 1) {
    if (cb->owner)
      tab_release(cb->owner);
    free(cb);
    return 1;
  }
  return 0;
}

static int CEF_CALLBACK favcb_has_one(cef_base_ref_counted_t *self) {
  pb_favicon_cb *cb = (pb_favicon_cb *)self;
  return atomic_load_explicit(&cb->ref_count, memory_order_acquire) == 1;
}

static int CEF_CALLBACK favcb_has_any(cef_base_ref_counted_t *self) {
  pb_favicon_cb *cb = (pb_favicon_cb *)self;
  return atomic_load_explicit(&cb->ref_count, memory_order_acquire) >= 1;
}

static void CEF_CALLBACK favcb_on_finished(cef_download_image_callback_t *self,
                                           const cef_string_t *image_url,
                                           int http_status_code,
                                           cef_image_t *image) {
  pb_favicon_cb *cb = (pb_favicon_cb *)self;
  (void)image_url;
  (void)http_status_code;
  if (image && cb->owner) {
    int pw = 0;
    int ph = 0;
    cef_binary_value_t *bin = image->get_as_bitmap(
        image, 1.0f, CEF_COLOR_TYPE_RGBA_8888, CEF_ALPHA_TYPE_POSTMULTIPLIED,
        &pw, &ph);
    if (bin) {
      const size_t sz = bin->get_size(bin);
      const size_t expected =
          (pw > 0 && ph > 0) ? (size_t)pw * (size_t)ph * 4u : 0u;
      if (expected > 0u && sz >= expected && pw <= 256 && ph <= 256) {
        pb_engine_tab *tab = cb->owner;
        pthread_mutex_lock(&tab->mu);
        if (expected > tab->favicon_cap) {
          uint8_t *grown = (uint8_t *)realloc(tab->favicon_rgba, expected);
          if (grown) {
            tab->favicon_rgba = grown;
            tab->favicon_cap = expected;
          }
        }
        if (tab->favicon_rgba && tab->favicon_cap >= expected) {
          bin->get_data(bin, tab->favicon_rgba, expected, 0);
          tab->state.favicon_w = pw;
          tab->state.favicon_h = ph;
          tab->state.favicon_rev++;
        }
        pthread_mutex_unlock(&tab->mu);
      }
      bin->base.release(&bin->base);
    }
  }
  if (image)
    image->base.release(&image->base);
}

static pb_favicon_cb *create_favicon_cb(pb_engine_tab *owner) {
  pb_favicon_cb *cb = (pb_favicon_cb *)calloc(1, sizeof(pb_favicon_cb));
  if (!cb)
    return NULL;
  atomic_init(&cb->ref_count, 1);
  tab_add_ref(owner);
  cb->owner = owner;
  cb->base.base.size = sizeof(cef_download_image_callback_t);
  cb->base.base.add_ref = favcb_add_ref;
  cb->base.base.release = favcb_release;
  cb->base.base.has_one_ref = favcb_has_one;
  cb->base.base.has_at_least_one_ref = favcb_has_any;
  cb->base.on_download_image_finished = favcb_on_finished;
  return cb;
}

// ---- cef_render_handler_t --------------------------------------------------

static void CEF_CALLBACK render_get_view_rect(cef_render_handler_t *self,
                                              cef_browser_t *browser,
                                              cef_rect_t *rect) {
  pb_engine_tab *tab = ((pb_render_wrap *)self)->owner;
  if (browser)
    browser->base.release(&browser->base);
  pthread_mutex_lock(&tab->mu);
  rect->x = 0;
  rect->y = 0;
  rect->width = tab->view_w > 0 ? tab->view_w : 1280;
  rect->height = tab->view_h > 0 ? tab->view_h : 680;
  pthread_mutex_unlock(&tab->mu);
}

static int CEF_CALLBACK render_get_screen_info(cef_render_handler_t *self,
                                               cef_browser_t *browser,
                                               cef_screen_info_t *info) {
  pb_engine_tab *tab = ((pb_render_wrap *)self)->owner;
  if (browser)
    browser->base.release(&browser->base);
  if (!info)
    return 0;
  pthread_mutex_lock(&tab->mu);
  int w = tab->view_w > 0 ? tab->view_w : 1280;
  int h = tab->view_h > 0 ? tab->view_h : 680;
  pthread_mutex_unlock(&tab->mu);
  info->device_scale_factor = 1.0f;
  info->depth = 24;
  info->depth_per_component = 8;
  info->is_monochrome = 0;
  info->rect.x = 0;
  info->rect.y = 0;
  info->rect.width = w;
  info->rect.height = h;
  info->available_rect = info->rect;
  return 1;
}

static void CEF_CALLBACK render_on_paint(cef_render_handler_t *self,
                                         cef_browser_t *browser,
                                         cef_paint_element_type_t type,
                                         size_t dirty_count,
                                         const cef_rect_t *dirty_rects,
                                         const void *buffer, int width,
                                         int height) {
  pb_engine_tab *tab = ((pb_render_wrap *)self)->owner;
  (void)dirty_count;
  (void)dirty_rects;
  if (browser)
    browser->base.release(&browser->base);
  if (type != PET_VIEW || !buffer || width <= 0 || height <= 0)
    return;

  const size_t pixels = (size_t)width * (size_t)height;
  const size_t bytes = pixels * 4u;
  const uint8_t *src = (const uint8_t *)buffer;

  pthread_mutex_lock(&tab->mu);
  if (bytes > tab->rgba_cap) {
    uint8_t *grown = (uint8_t *)realloc(tab->rgba, bytes);
    if (!grown) {
      pthread_mutex_unlock(&tab->mu);
      return;
    }
    tab->rgba = grown;
    tab->rgba_cap = bytes;
  }
  uint8_t *dst = tab->rgba;
  for (size_t i = 0; i < pixels; ++i) {
    const size_t o = i * 4u;
    dst[o + 0] = src[o + 2]; // R <- B
    dst[o + 1] = src[o + 1]; // G <- G
    dst[o + 2] = src[o + 0]; // B <- R
    dst[o + 3] = 0xFFu;      // opaque viewport surface
  }
  tab->state.width = width;
  tab->state.height = height;
  tab->state.frame_rev++;
  pthread_mutex_unlock(&tab->mu);
}

// ---- cef_display_handler_t -------------------------------------------------

static void CEF_CALLBACK display_on_address_change(cef_display_handler_t *self,
                                                   cef_browser_t *browser,
                                                   cef_frame_t *frame,
                                                   const cef_string_t *url) {
  pb_engine_tab *tab = ((pb_display_wrap *)self)->owner;
  int main_frame = frame ? frame->is_main(frame) : 0;
  if (main_frame) {
    char next_url[2048] = "";
    char old_host[256] = "";
    char new_host[256] = "";
    copy_cef_string_to_buf(url, next_url, sizeof(next_url));
    pthread_mutex_lock(&tab->mu);
    extract_url_host(tab->state.url, old_host, sizeof(old_host));
    extract_url_host(next_url, new_host, sizeof(new_host));
    if (strcmp(old_host, new_host) != 0) {
      tab->state.blocked_trackers = 0;
      tab->state.blocked_images = 0;
      tab->state.blocked_popups = 0;
      tab->state.https_upgrades = 0;
    }
    snprintf(tab->state.url, sizeof(tab->state.url), "%s", next_url);
    pthread_mutex_unlock(&tab->mu);
  }
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
}

static void CEF_CALLBACK display_on_title_change(cef_display_handler_t *self,
                                                 cef_browser_t *browser,
                                                 const cef_string_t *title) {
  pb_engine_tab *tab = ((pb_display_wrap *)self)->owner;
  pthread_mutex_lock(&tab->mu);
  copy_cef_string_to_buf(title, tab->state.title, sizeof(tab->state.title));
  pthread_mutex_unlock(&tab->mu);
  if (browser)
    browser->base.release(&browser->base);
}

static void CEF_CALLBACK display_on_status_message(cef_display_handler_t *self,
                                                   cef_browser_t *browser,
                                                   const cef_string_t *value) {
  pb_engine_tab *tab = ((pb_display_wrap *)self)->owner;
  pthread_mutex_lock(&tab->mu);
  copy_cef_string_to_buf(value, tab->state.status, sizeof(tab->state.status));
  pthread_mutex_unlock(&tab->mu);
  if (browser)
    browser->base.release(&browser->base);
}

static void CEF_CALLBACK display_on_favicon_urlchange(
    cef_display_handler_t *self, cef_browser_t *browser,
    cef_string_list_t icon_urls) {
  pb_engine_tab *tab = ((pb_display_wrap *)self)->owner;
  if (browser && icon_urls) {
    const size_t n = cef_string_list_size(icon_urls);
    for (size_t i = 0; i < n; ++i) {
      cef_string_t item = {0};
      if (!cef_string_list_value(icon_urls, i, &item)) {
        cef_string_clear(&item);
        continue;
      }
      char url_buf[2048] = "";
      copy_cef_string_to_buf(&item, url_buf, sizeof(url_buf));
      if (url_buf[0] != '\0') {
        int should_fetch = 0;
        pthread_mutex_lock(&tab->mu);
        if (strcmp(tab->last_favicon_url, url_buf) != 0) {
          snprintf(tab->last_favicon_url, sizeof(tab->last_favicon_url), "%s",
                   url_buf);
          should_fetch = 1;
        }
        pthread_mutex_unlock(&tab->mu);
        if (should_fetch) {
          cef_browser_host_t *host = browser->get_host(browser);
          if (host) {
            pb_favicon_cb *cb = create_favicon_cb(tab);
            if (cb)
              host->download_image(host, &item, 1, 32u, 0, &cb->base);
            host->base.release(&host->base);
          }
        }
        cef_string_clear(&item);
        break;
      }
      cef_string_clear(&item);
    }
  }
  if (browser)
    browser->base.release(&browser->base);
}

static int map_cef_cursor_type(cef_cursor_type_t type) {
  switch (type) {
  case CT_HAND: return 1;
  case CT_IBEAM:
  case CT_VERTICALTEXT: return 2;
  case CT_WAIT: return 3;
  case CT_PROGRESS: return 4;
  case CT_CROSS: return 5;
  case CT_MOVE:
  case CT_GRAB:
  case CT_GRABBING: return 6;
  case CT_EASTRESIZE:
  case CT_WESTRESIZE:
  case CT_EASTWESTRESIZE:
  case CT_COLUMNRESIZE: return 7;
  case CT_NORTHRESIZE:
  case CT_SOUTHRESIZE:
  case CT_NORTHSOUTHRESIZE:
  case CT_ROWRESIZE: return 8;
  case CT_NORTHWESTRESIZE:
  case CT_SOUTHEASTRESIZE:
  case CT_NORTHWESTSOUTHEASTRESIZE: return 9;
  case CT_NORTHEASTRESIZE:
  case CT_SOUTHWESTRESIZE:
  case CT_NORTHEASTSOUTHWESTRESIZE: return 10;
  case CT_NOTALLOWED:
  case CT_NODROP: return 11;
  default: return 0;
  }
}

static int CEF_CALLBACK display_on_cursor_change(
    cef_display_handler_t *self, cef_browser_t *browser,
    cef_cursor_handle_t cursor, cef_cursor_type_t type,
    const cef_cursor_info_t *custom_cursor_info) {
  pb_engine_tab *tab = ((pb_display_wrap *)self)->owner;
  (void)cursor;
  (void)custom_cursor_info;
  pthread_mutex_lock(&tab->mu);
  tab->state.cursor_type = map_cef_cursor_type(type);
  pthread_mutex_unlock(&tab->mu);
  if (browser)
    browser->base.release(&browser->base);
  return 1;
}

// ---- cef_load_handler_t ----------------------------------------------------

static pb_net_audit_ring g_audit_ring;
static pthread_mutex_t g_audit_mu = PTHREAD_MUTEX_INITIALIZER;

static void cef_audit_record(const char *reason, const char *url) {
  pthread_mutex_lock(&g_audit_mu);
  pb_net_audit_record_ring(&g_audit_ring, reason, url);
  pthread_mutex_unlock(&g_audit_mu);
}

static void pb_cef_capture_tls_info(pb_engine_tab *tab, cef_browser_t *browser) {
  if (!tab || !browser)
    return;
  cef_browser_host_t *host = browser->get_host(browser);
  if (!host)
    return;
  cef_navigation_entry_t *entry = host->get_visible_navigation_entry(host);
  if (entry) {
    cef_sslstatus_t *ssl = entry->get_sslstatus(entry);
    if (ssl) {
      if (ssl->is_secure_connection(ssl)) {
        const char *ver_s = "TLS";
        switch (ssl->get_sslversion(ssl)) {
        case SSL_CONNECTION_VERSION_TLS1_3: ver_s = "TLSv1.3"; break;
        case SSL_CONNECTION_VERSION_TLS1_2: ver_s = "TLSv1.2"; break;
        case SSL_CONNECTION_VERSION_TLS1_1: ver_s = "TLSv1.1"; break;
        case SSL_CONNECTION_VERSION_TLS1: ver_s = "TLSv1.0"; break;
        case SSL_CONNECTION_VERSION_QUIC: ver_s = "QUIC/TLSv1.3"; break;
        default: ver_s = "TLS"; break;
        }
        char subj_buf[128] = "";
        char iss_buf[128] = "";
        char fp_buf[96] = "";
        char cipher_buf[64] = "BoringSSL AEAD";
        cef_x509_certificate_t *cert = ssl->get_x509_certificate(ssl);
        if (cert) {
          cef_x509_cert_principal_t *sp = cert->get_subject(cert);
          if (sp) {
            cef_string_userfree_t dn = sp->get_display_name(sp);
            copy_cef_string_to_buf(dn, subj_buf, sizeof(subj_buf));
            if (dn)
              cef_string_userfree_free(dn);
            sp->base.release(&sp->base);
          }
          cef_x509_cert_principal_t *ip = cert->get_issuer(cert);
          if (ip) {
            cef_string_userfree_t dn = ip->get_display_name(ip);
            copy_cef_string_to_buf(dn, iss_buf, sizeof(iss_buf));
            if (dn)
              cef_string_userfree_free(dn);
            ip->base.release(&ip->base);
          }
          cef_binary_value_t *der = cert->get_derencoded(cert);
          if (der) {
            size_t dsz = der->get_size(der);
            if (dsz > 0 && dsz < 65536) {
              uint8_t *dbuf = (uint8_t *)malloc(dsz);
              if (dbuf) {
                size_t got = der->get_data(der, dbuf, dsz, 0);
                if (got == dsz)
                  pb_sha256_colon_hex(dbuf, dsz, fp_buf, sizeof(fp_buf));
                free(dbuf);
              }
            }
            der->base.release(&der->base);
          }
          cert->base.release(&cert->base);
        }
        char nav_host[256] = "";
        cef_string_userfree_t nu = entry->get_url(entry);
        if (nu) {
          char ubuf[1024] = "";
          copy_cef_string_to_buf(nu, ubuf, sizeof(ubuf));
          cef_string_userfree_free(nu);
          pb_net_extract_host(ubuf, nav_host, sizeof(nav_host));
        }
        if (nav_host[0] && fp_buf[0] && pb_tls_tofu_check(nav_host, fp_buf)) {
          cef_audit_record("tofu-mismatch", nav_host);
          snprintf(cipher_buf, sizeof(cipher_buf),
                   "BoringSSL AEAD [TOFU CERT CHANGED!]");
        }
        pthread_mutex_lock(&tab->mu);
        snprintf(tab->state.tls_version, sizeof(tab->state.tls_version), "%s",
                 ver_s);
        snprintf(tab->state.tls_cipher, sizeof(tab->state.tls_cipher), "%s",
                 cipher_buf);
        snprintf(tab->state.tls_subject, sizeof(tab->state.tls_subject), "%s",
                 subj_buf);
        snprintf(tab->state.tls_issuer, sizeof(tab->state.tls_issuer), "%s",
                 iss_buf);
        snprintf(tab->state.tls_fingerprint, sizeof(tab->state.tls_fingerprint),
                 "%s", fp_buf);
        pthread_mutex_unlock(&tab->mu);
      }
      ssl->base.release(&ssl->base);
    }
    entry->base.release(&entry->base);
  }
  host->base.release(&host->base);
}

static void pb_cef_inject_page_scripts(cef_frame_t *frame, int is_load_end) {
  if (!frame || !frame->is_main(frame))
    return;
  cef_string_userfree_t u = frame->get_url(frame);
  char ubuf[1024] = "";
  copy_cef_string_to_buf(u, ubuf, sizeof(ubuf));
  if (u)
    cef_string_userfree_free(u);
  if (strncmp(ubuf, "http://", 7) != 0 && strncmp(ubuf, "https://", 8) != 0)
    return;
  pb_engine_policy pol = snapshot_policy();
  char js[8192];
  if (!is_load_end) {
    if (pb_build_privacy_inject_js(&pol, js, sizeof(js)) > 0) {
      cef_string_t cs = {0}, us = {0};
      set_cef_string(&cs, js);
      set_cef_string(&us, "pb-privacy://hardening");
      frame->execute_java_script(frame, &cs, &us, 0);
      cef_string_clear(&cs);
      cef_string_clear(&us);
    }
  } else if (pol.reader_mode > 0) {
    if (pb_build_reader_mode_js(pol.reader_mode == 1 ? 1 : 0, js, sizeof(js)) >
        0) {
      cef_string_t cs = {0}, us = {0};
      set_cef_string(&cs, js);
      set_cef_string(&us, "pb-privacy://reader");
      frame->execute_java_script(frame, &cs, &us, 0);
      cef_string_clear(&cs);
      cef_string_clear(&us);
    }
  }
}

static void CEF_CALLBACK load_on_loading_state_change(cef_load_handler_t *self,
                                                      cef_browser_t *browser,
                                                      int is_loading,
                                                      int can_go_back,
                                                      int can_go_forward) {
  pb_engine_tab *tab = ((pb_load_wrap *)self)->owner;
  pthread_mutex_lock(&tab->mu);
  tab->state.loading = is_loading ? 1 : 0;
  tab->state.can_go_back = can_go_back ? 1 : 0;
  tab->state.can_go_forward = can_go_forward ? 1 : 0;
  pthread_mutex_unlock(&tab->mu);
  if (!is_loading && browser)
    pb_cef_capture_tls_info(tab, browser);
  if (browser)
    browser->base.release(&browser->base);
}

static void CEF_CALLBACK load_on_load_start(cef_load_handler_t *self,
                                            cef_browser_t *browser,
                                            cef_frame_t *frame,
                                            cef_transition_type_t trans) {
  pb_engine_tab *tab = ((pb_load_wrap *)self)->owner;
  (void)trans;
  if (frame) {
    pb_cef_inject_page_scripts(frame, 0);
    pb_ext_inject_for_frame(frame, 1);
    if (frame->is_main(frame)) {
      cef_string_userfree_t u = frame->get_url(frame);
      char ubuf[2048] = "";
      copy_cef_string_to_buf(u, ubuf, sizeof(ubuf));
      if (u)
        cef_string_userfree_free(u);
      pb_ext_notify_tab_load(tab, ubuf, 0);
    }
    frame->base.release(&frame->base);
  }
  if (browser)
    browser->base.release(&browser->base);
}

static void CEF_CALLBACK load_on_load_end(cef_load_handler_t *self,
                                          cef_browser_t *browser,
                                          cef_frame_t *frame,
                                          int http_status) {
  pb_engine_tab *tab = ((pb_load_wrap *)self)->owner;
  (void)http_status;
  if (frame) {
    pb_cef_inject_page_scripts(frame, 0);
    pb_cef_inject_page_scripts(frame, 1);
    pb_ext_inject_for_frame(frame, 0);
    if (frame->is_main(frame)) {
      if (browser)
        pb_cef_capture_tls_info(tab, browser);
      cef_string_userfree_t u = frame->get_url(frame);
      char ubuf[2048] = "";
      copy_cef_string_to_buf(u, ubuf, sizeof(ubuf));
      if (u)
        cef_string_userfree_free(u);
      pb_ext_notify_tab_load(tab, ubuf, 1);
    }
    frame->base.release(&frame->base);
  }
  if (browser)
    browser->base.release(&browser->base);
}

// ---- cef_life_span_handler_t -----------------------------------------------

static int CEF_CALLBACK lifespan_on_before_popup(
    cef_life_span_handler_t *self, cef_browser_t *browser, cef_frame_t *frame,
    int popup_id, const cef_string_t *target_url,
    const cef_string_t *target_frame_name,
    cef_window_open_disposition_t target_disposition, int user_gesture,
    const cef_popup_features_t *popupFeatures, cef_window_info_t *windowInfo,
    cef_client_t **client, cef_browser_settings_t *settings,
    cef_dictionary_value_t **extra_info, int *no_javascript_access) {
  pb_engine_tab *tab = ((pb_lifespan_wrap *)self)->owner;
  (void)popup_id;
  (void)target_frame_name;
  (void)target_disposition;
  (void)user_gesture;
  (void)popupFeatures;
  (void)windowInfo;
  (void)client;
  (void)settings;
  (void)extra_info;
  (void)no_javascript_access;
  pb_engine_policy pol = snapshot_policy();
  if (pol.block_popups && !user_gesture) {
    pthread_mutex_lock(&tab->mu);
    tab->state.blocked_popups++;
    pthread_mutex_unlock(&tab->mu);
  } else if (target_url && target_url->str && target_url->length > 0) {
    pthread_mutex_lock(&tab->mu);
    copy_cef_string_to_buf(target_url, tab->state.popup_url,
                           sizeof(tab->state.popup_url));
    tab->state.popup_rev++;
    pthread_mutex_unlock(&tab->mu);
  }
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return 1; // suppress raw popup window; UI opens target_url in a new tab
}

static void CEF_CALLBACK lifespan_on_after_created(
    cef_life_span_handler_t *self, cef_browser_t *browser) {
  pb_engine_tab *tab = ((pb_lifespan_wrap *)self)->owner;
  pthread_mutex_lock(&tab->mu);
  if (tab->browser)
    tab->browser->base.release(&tab->browser->base);
  tab->browser = browser; // takes ownership of incoming ref
  pthread_mutex_unlock(&tab->mu);
}

static void CEF_CALLBACK lifespan_on_before_close(
    cef_life_span_handler_t *self, cef_browser_t *browser) {
  pb_engine_tab *tab = ((pb_lifespan_wrap *)self)->owner;
  pthread_mutex_lock(&tab->mu);
  if (tab->browser) {
    tab->browser->base.release(&tab->browser->base);
    tab->browser = NULL;
  }
  pthread_mutex_unlock(&tab->mu);
  if (browser)
    browser->base.release(&browser->base);
}

// ---- cef_find_handler_t ----------------------------------------------------

static void CEF_CALLBACK find_on_result(cef_find_handler_t *self,
                                        cef_browser_t *browser, int identifier,
                                        int count,
                                        const cef_rect_t *selection_rect,
                                        int active_ordinal, int final_update) {
  pb_engine_tab *tab = ((pb_find_wrap *)self)->owner;
  (void)identifier;
  (void)selection_rect;
  (void)final_update;
  pthread_mutex_lock(&tab->mu);
  tab->state.find_count = count;
  tab->state.find_active = active_ordinal;
  pthread_mutex_unlock(&tab->mu);
  if (browser)
    browser->base.release(&browser->base);
}

// ---- cef_context_menu_handler_t --------------------------------------------

static int CEF_CALLBACK ctx_run_context_menu(
    cef_context_menu_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_context_menu_params_t *params,
    cef_menu_model_t *model, cef_run_context_menu_callback_t *callback) {
  pb_engine_tab *tab = ((pb_ctxmenu_wrap *)self)->owner;
  if (params) {
    const int x = params->get_xcoord(params);
    const int y = params->get_ycoord(params);
    const int editable = params->is_editable(params) ? 1 : 0;
    cef_string_userfree_t link = params->get_link_url(params);
    cef_string_userfree_t sel = params->get_selection_text(params);

    pthread_mutex_lock(&tab->mu);
    tab->state.ctx_x = x;
    tab->state.ctx_y = y;
    tab->state.ctx_is_editable = editable;
    copy_cef_string_to_buf(link, tab->state.ctx_link_url,
                           sizeof(tab->state.ctx_link_url));
    copy_cef_string_to_buf(sel, tab->state.ctx_selection,
                           sizeof(tab->state.ctx_selection));
    tab->state.ctx_has_selection = tab->state.ctx_selection[0] != '\0' ? 1 : 0;
    tab->state.context_menu_rev++;
    pthread_mutex_unlock(&tab->mu);

    if (link)
      cef_string_userfree_free(link);
    if (sel)
      cef_string_userfree_free(sel);
    params->base.release(&params->base);
  }
  if (callback) {
    callback->cancel(callback);
    callback->base.release(&callback->base);
  }
  if (model)
    model->base.release(&model->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return 1; // handled natively by Progressive Browser's skiff context menu
}

// ---- cef_download_handler_t ------------------------------------------------

static int CEF_CALLBACK download_can_download(cef_download_handler_t *self,
                                              cef_browser_t *browser,
                                              const cef_string_t *url,
                                              const cef_string_t *method) {
  (void)self;
  (void)url;
  (void)method;
  if (browser)
    browser->base.release(&browser->base);
  return 1;
}

static int CEF_CALLBACK download_on_before_download(
    cef_download_handler_t *self, cef_browser_t *browser,
    cef_download_item_t *download_item, const cef_string_t *suggested_name,
    cef_before_download_callback_t *callback) {
  (void)self;
  char name_buf[256] = "download";
  if (suggested_name) {
    copy_cef_string_to_buf(suggested_name, name_buf, sizeof(name_buf));
    if (name_buf[0] == '\0')
      snprintf(name_buf, sizeof(name_buf), "download");
  }
  // #52: Sanitize filename against path traversal, control chars & BiDi/RLO spoofing.
  char safe_name[256] = "download";
  pb_net_sanitize_download_filename(name_buf, safe_name, sizeof(safe_name));
  snprintf(name_buf, sizeof(name_buf), "%s", safe_name);
  pb_engine_policy pol = snapshot_policy();
  const char *home = getenv("HOME");
  char dl_dir[PATH_MAX + 64] = "/tmp";
  if (pol.downloads_dir[0] == '~' &&
      (pol.downloads_dir[1] == '/' || pol.downloads_dir[1] == '\0') &&
      home && home[0] != '\0') {
    snprintf(dl_dir, sizeof(dl_dir), "%s%s", home, pol.downloads_dir + 1);
  } else if (pol.downloads_dir[0] != '\0') {
    snprintf(dl_dir, sizeof(dl_dir), "%s", pol.downloads_dir);
  } else if (home && home[0] != '\0') {
    snprintf(dl_dir, sizeof(dl_dir), "%s/Downloads", home);
  }
  mkdir(dl_dir, 0755);
  char full_path[PATH_MAX + 384] = "";
  snprintf(full_path, sizeof(full_path), "%s/%s", dl_dir, name_buf);

  if (callback) {
    cef_string_t cef_path = {0};
    set_cef_string(&cef_path, full_path);
    callback->cont(callback, &cef_path, pol.downloads_always_ask ? 1 : 0);
    cef_string_clear(&cef_path);
    callback->base.release(&callback->base);
  }
  if (download_item)
    download_item->base.release(&download_item->base);
  if (browser)
    browser->base.release(&browser->base);
  return 1;
}

static void CEF_CALLBACK download_on_download_updated(
    cef_download_handler_t *self, cef_browser_t *browser,
    cef_download_item_t *download_item,
    cef_download_item_callback_t *callback) {
  (void)self;
  if (download_item) {
    pb_engine_download_info info = {0};
    info.id = download_item->get_id(download_item);
    info.percent = download_item->get_percent_complete(download_item);
    info.in_progress = download_item->is_in_progress(download_item) ? 1 : 0;
    info.complete = download_item->is_complete(download_item) ? 1 : 0;
    info.canceled = download_item->is_canceled(download_item) ? 1 : 0;
    info.received_bytes = download_item->get_received_bytes(download_item);
    info.total_bytes = download_item->get_total_bytes(download_item);

    cef_string_userfree_t fp = download_item->get_full_path(download_item);
    cef_string_userfree_t sn =
        download_item->get_suggested_file_name(download_item);
    cef_string_userfree_t u = download_item->get_url(download_item);
    copy_cef_string_to_buf(fp, info.full_path, sizeof(info.full_path));
    copy_cef_string_to_buf(sn, info.filename, sizeof(info.filename));
    copy_cef_string_to_buf(u, info.url, sizeof(info.url));
    if (info.filename[0] == '\0' && info.full_path[0] != '\0') {
      const char *slash = strrchr(info.full_path, '/');
      snprintf(info.filename, sizeof(info.filename), "%s",
               slash ? (slash + 1) : info.full_path);
    }
    if (fp)
      cef_string_userfree_free(fp);
    if (sn)
      cef_string_userfree_free(sn);
    if (u)
      cef_string_userfree_free(u);

    pthread_mutex_lock(&g_downloads_mu);
    int found = -1;
    for (int i = 0; i < g_download_count; ++i) {
      if (g_downloads[i].id == info.id) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      g_downloads[found] = info;
    } else {
      if (g_download_count < PB_MAX_DOWNLOADS) {
        memmove(&g_downloads[1], &g_downloads[0],
                (size_t)g_download_count * sizeof(pb_engine_download_info));
        g_download_count++;
      } else {
        memmove(&g_downloads[1], &g_downloads[0],
                (size_t)(PB_MAX_DOWNLOADS - 1) *
                    sizeof(pb_engine_download_info));
      }
      g_downloads[0] = info;
    }
    pthread_mutex_unlock(&g_downloads_mu);

    download_item->base.release(&download_item->base);
  }
  if (callback)
    callback->base.release(&callback->base);
  if (browser)
    browser->base.release(&browser->base);
}

// ---- cef_request_handler_t & cef_resource_request_handler_t ----------------

static pb_img_req_kind classify_img_req(cef_resource_type_t rtype) {
  switch (rtype) {
  case RT_IMAGE:
  case RT_FAVICON:
    return PB_IMG_REQ_IMAGE;
  case RT_SUB_RESOURCE:
  case RT_PREFETCH:
  case RT_OBJECT:
  case RT_MEDIA:
  case RT_XHR:
    return PB_IMG_REQ_SUBRESOURCE;
  case RT_MAIN_FRAME:
  case RT_SUB_FRAME:
    return PB_IMG_REQ_NAVIGATION;
  default:
    return PB_IMG_REQ_IGNORE;
  }
}

typedef struct pb_drop_response_filter {
  cef_response_filter_t base;
  atomic_int ref_count;
} pb_drop_response_filter;

static void CEF_CALLBACK drop_filter_add_ref(cef_base_ref_counted_t *self) {
  pb_drop_response_filter *f = (pb_drop_response_filter *)self;
  atomic_fetch_add(&f->ref_count, 1);
}

static int CEF_CALLBACK drop_filter_release(cef_base_ref_counted_t *self) {
  pb_drop_response_filter *f = (pb_drop_response_filter *)self;
  if (atomic_fetch_sub(&f->ref_count, 1) == 1) {
    free(f);
    return 1;
  }
  return 0;
}

static int CEF_CALLBACK drop_filter_has_one(cef_base_ref_counted_t *self) {
  pb_drop_response_filter *f = (pb_drop_response_filter *)self;
  return atomic_load(&f->ref_count) == 1;
}

static int CEF_CALLBACK drop_filter_has_any(cef_base_ref_counted_t *self) {
  pb_drop_response_filter *f = (pb_drop_response_filter *)self;
  return atomic_load(&f->ref_count) > 0;
}

static int CEF_CALLBACK drop_filter_init(cef_response_filter_t *self) {
  (void)self;
  return 1;
}

static cef_response_filter_status_t CEF_CALLBACK drop_filter_filter(
    cef_response_filter_t *self, void *data_in, size_t data_in_size,
    size_t *data_in_read, void *data_out, size_t data_out_size,
    size_t *data_out_written) {
  (void)self;
  (void)data_in;
  (void)data_out;
  (void)data_out_size;
  if (data_in_read)
    *data_in_read = data_in_size;
  if (data_out_written)
    *data_out_written = 0;
  return RESPONSE_FILTER_DONE;
}

static cef_response_filter_t *pb_create_drop_response_filter(void) {
  pb_drop_response_filter *f =
      (pb_drop_response_filter *)calloc(1, sizeof(pb_drop_response_filter));
  if (!f)
    return NULL;
  atomic_init(&f->ref_count, 1);
  f->base.base.size = sizeof(cef_response_filter_t);
  f->base.base.add_ref = drop_filter_add_ref;
  f->base.base.release = drop_filter_release;
  f->base.base.has_one_ref = drop_filter_has_one;
  f->base.base.has_at_least_one_ref = drop_filter_has_any;
  f->base.init_filter = drop_filter_init;
  f->base.filter = drop_filter_filter;
  return &f->base;
}

// Streaming pure-C11 GNU LibreJS script-body verifier filter for RT_SCRIPT.
// Buffers up to 16 KiB of JS response bytes, inspects @license magnet:,
// SPDX-License-Identifier:, @licstart/@licend, and trivial-script heuristics
// via pb_librejs_check_source(), and in Enforce mode replaces non-free scripts
// with a benign comment while allowing free software hosted on ANY domain.
typedef struct pb_librejs_response_filter {
  cef_response_filter_t base;
  atomic_int ref_count;
  pb_engine_tab *tab;
  int enforce;
  int decided; // 0=buffering, 1=pass-through, 2=replace-blocked
  char url[256];
  uint8_t buf[16384];
  size_t buf_len;
  size_t buf_pos;
  size_t stub_pos;
} pb_librejs_response_filter;

static const char kPbLibreJsBlockedStub[] =
    "/* [Progressive Browser GNU LibreJS] Blocked non-free JavaScript */\n";

static void CEF_CALLBACK ljs_filter_add_ref(cef_base_ref_counted_t *self) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)self;
  atomic_fetch_add(&f->ref_count, 1);
}

static int CEF_CALLBACK ljs_filter_release(cef_base_ref_counted_t *self) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)self;
  if (atomic_fetch_sub(&f->ref_count, 1) == 1) {
    if (f->tab)
      tab_release(f->tab);
    free(f);
    return 1;
  }
  return 0;
}

static int CEF_CALLBACK ljs_filter_has_one(cef_base_ref_counted_t *self) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)self;
  return atomic_load(&f->ref_count) == 1;
}

static int CEF_CALLBACK ljs_filter_has_any(cef_base_ref_counted_t *self) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)self;
  return atomic_load(&f->ref_count) > 0;
}

static int CEF_CALLBACK ljs_filter_init(cef_response_filter_t *self) {
  (void)self;
  return 1;
}

static cef_response_filter_status_t CEF_CALLBACK ljs_filter_filter(
    cef_response_filter_t *self, void *data_in, size_t data_in_size,
    size_t *data_in_read, void *data_out, size_t data_out_size,
    size_t *data_out_written) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)self;
  size_t in_used = 0;
  size_t out_used = 0;

  if (f->decided == 0) {
    if (data_in && data_in_size > 0 && f->buf_len < sizeof(f->buf)) {
      size_t take = sizeof(f->buf) - f->buf_len;
      if (take > data_in_size)
        take = data_in_size;
      memcpy(f->buf + f->buf_len, data_in, take);
      f->buf_len += take;
      in_used += take;
    }
    if (f->buf_len >= sizeof(f->buf) || !data_in || data_in_size == 0) {
      char lic[64] = "";
      pb_librejs_verdict v = pb_librejs_check_source(
          (const char *)f->buf, f->buf_len, lic, sizeof(lic));
      int is_free = pb_librejs_verdict_is_free(v);
      if (f->tab) {
        pthread_mutex_lock(&f->tab->mu);
        if (is_free)
          f->tab->state.librejs_free_scripts++;
        else
          f->tab->state.librejs_blocked_scripts++;
        pthread_mutex_unlock(&f->tab->mu);
      }
      if (!is_free)
        cef_audit_record(f->enforce ? "librejs-block" : "librejs-audit",
                         f->url);
      f->decided = (!is_free && f->enforce) ? 2 : 1;
    } else {
      if (data_in_read)
        *data_in_read = in_used;
      if (data_out_written)
        *data_out_written = 0;
      return RESPONSE_FILTER_NEED_MORE_DATA;
    }
  }

  if (f->decided == 2) {
    in_used = data_in_size;
    size_t slen = sizeof(kPbLibreJsBlockedStub) - 1u;
    if (f->stub_pos < slen && data_out && data_out_size > 0) {
      size_t w = slen - f->stub_pos;
      if (w > data_out_size)
        w = data_out_size;
      memcpy(data_out, kPbLibreJsBlockedStub + f->stub_pos, w);
      f->stub_pos += w;
      out_used = w;
    }
    if (data_in_read)
      *data_in_read = in_used;
    if (data_out_written)
      *data_out_written = out_used;
    return (f->stub_pos >= slen) ? RESPONSE_FILTER_DONE
                                 : RESPONSE_FILTER_NEED_MORE_DATA;
  }

  // decided == 1: flush buffered prefix then stream remaining input untouched.
  if (f->buf_pos < f->buf_len && data_out && out_used < data_out_size) {
    size_t w = f->buf_len - f->buf_pos;
    if (w > data_out_size - out_used)
      w = data_out_size - out_used;
    memcpy((uint8_t *)data_out + out_used, f->buf + f->buf_pos, w);
    f->buf_pos += w;
    out_used += w;
  }
  if (f->buf_pos >= f->buf_len && data_in && in_used < data_in_size &&
      data_out && out_used < data_out_size) {
    size_t w = data_in_size - in_used;
    if (w > data_out_size - out_used)
      w = data_out_size - out_used;
    memcpy((uint8_t *)data_out + out_used, (const uint8_t *)data_in + in_used,
           w);
    in_used += w;
    out_used += w;
  }
  if (data_in_read)
    *data_in_read = in_used;
  if (data_out_written)
    *data_out_written = out_used;
  if ((!data_in || data_in_size == 0) && f->buf_pos >= f->buf_len)
    return RESPONSE_FILTER_DONE;
  return RESPONSE_FILTER_NEED_MORE_DATA;
}

static cef_response_filter_t *pb_create_librejs_response_filter(
    pb_engine_tab *tab, int enforce, const char *url) {
  pb_librejs_response_filter *f = (pb_librejs_response_filter *)calloc(
      1, sizeof(pb_librejs_response_filter));
  if (!f)
    return NULL;
  atomic_init(&f->ref_count, 1);
  f->tab = tab;
  if (tab)
    tab_add_ref(tab);
  f->enforce = enforce ? 1 : 0;
  snprintf(f->url, sizeof(f->url), "%s", url ? url : "");
  f->base.base.size = sizeof(cef_response_filter_t);
  f->base.base.add_ref = ljs_filter_add_ref;
  f->base.base.release = ljs_filter_release;
  f->base.base.has_one_ref = ljs_filter_has_one;
  f->base.base.has_at_least_one_ref = ljs_filter_has_any;
  f->base.init_filter = ljs_filter_init;
  f->base.filter = ljs_filter_filter;
  return &f->base;
}

static unsigned int pb_cef_rt_to_fl_bit(cef_resource_type_t rt) {
  switch (rt) {
  case RT_MAIN_FRAME: return PB_FL_RT_MAIN_FRAME;
  case RT_SUB_FRAME: return PB_FL_RT_SUB_FRAME;
  case RT_STYLESHEET: return PB_FL_RT_STYLESHEET;
  case RT_SCRIPT:
  case RT_WORKER:
  case RT_SHARED_WORKER:
  case RT_SERVICE_WORKER: return PB_FL_RT_SCRIPT;
  case RT_IMAGE: return PB_FL_RT_IMAGE;
  case RT_FONT_RESOURCE: return PB_FL_RT_FONT;
  case RT_XHR: return PB_FL_RT_XHR;
  case RT_PING: return PB_FL_RT_PING;
  case RT_MEDIA: return PB_FL_RT_MEDIA;
  default: return PB_FL_RT_OTHER;
  }
}

static cef_return_value_t CEF_CALLBACK resreq_on_before_resource_load(
    cef_resource_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, cef_callback_t *callback) {
  pb_engine_tab *tab = ((pb_resreq_wrap *)self)->owner;
  cef_return_value_t rv = RV_CONTINUE;
  if (request) {
    pb_engine_policy pol = snapshot_policy();
    cef_resource_type_t rtype = request->get_resource_type(request);
    pb_img_req_kind img_kind = classify_img_req(rtype);
    cef_string_userfree_t u = request->get_url(request);
    char url_buf[2048] = "";
    copy_cef_string_to_buf(u, url_buf, sizeof(url_buf));
    if (u)
      cef_string_userfree_free(u);

    int effective_etp =
        pol.tracking_protection == 3
            ? (pol.block_tracking_content ? 1 : 0)
            : pol.tracking_protection;

    // #1: Block public origins from probing loopback / RFC1918 / 0.0.0.0.
    char init_url_buf[2048] = "";
    {
      cef_string_userfree_t ref_s = request->get_referrer_url(request);
      if (ref_s && ref_s->length > 0)
        copy_cef_string_to_buf(ref_s, init_url_buf, sizeof(init_url_buf));
      if (ref_s)
        cef_string_userfree_free(ref_s);
      if (init_url_buf[0] == '\0' && rtype != RT_MAIN_FRAME) {
        pthread_mutex_lock(&tab->mu);
        snprintf(init_url_buf, sizeof(init_url_buf), "%s", tab->state.url);
        pthread_mutex_unlock(&tab->mu);
      }
    }
    // #2: Detect speculative prefetch / prerender headers.
    char sec_purpose_buf[128] = "";
    char purpose_buf[128] = "";
    if (pol.block_speculation_prefetch) {
      cef_string_t spk = {0}, pk = {0};
      set_cef_string(&spk, "Sec-Purpose");
      set_cef_string(&pk, "Purpose");
      cef_string_userfree_t spv = request->get_header_by_name(request, &spk);
      cef_string_userfree_t pv = request->get_header_by_name(request, &pk);
      copy_cef_string_to_buf(spv, sec_purpose_buf, sizeof(sec_purpose_buf));
      copy_cef_string_to_buf(pv, purpose_buf, sizeof(purpose_buf));
      if (spv)
        cef_string_userfree_free(spv);
      if (pv)
        cef_string_userfree_free(pv);
      cef_string_clear(&spk);
      cef_string_clear(&pk);
    }

    // #26: Detect background CSP / Reporting POST beacons.
    char ctype_buf[128] = "";
    if (pol.block_csp_reports) {
      cef_string_t ctk = {0};
      set_cef_string(&ctk, "Content-Type");
      cef_string_userfree_t ctv = request->get_header_by_name(request, &ctk);
      copy_cef_string_to_buf(ctv, ctype_buf, sizeof(ctype_buf));
      if (ctv)
        cef_string_userfree_free(ctv);
      cef_string_clear(&ctk);
    }

    if (pb_net_is_offline_blocked(url_buf, &pol)) {
      cef_audit_record("offline-mode", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_is_blocked_external_scheme(url_buf, &pol)) {
      cef_audit_record("external-proto", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_local_requests++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_url_has_embedded_credentials(url_buf, &pol)) {
      cef_audit_record("url-creds", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_is_mixed_content(init_url_buf, url_buf,
                                       rtype == RT_MAIN_FRAME ? 1 : 0, &pol)) {
      cef_audit_record("mixed-content", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_is_csp_report_request(ctype_buf, &pol)) {
      cef_audit_record("csp-report", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_should_block_local_access(
            init_url_buf, url_buf, rtype == RT_MAIN_FRAME ? 1 : 0, &pol)) {
      cef_audit_record("localhost-lna", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_local_requests++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_net_is_speculative_request(
                   sec_purpose_buf, purpose_buf,
                   rtype == RT_PREFETCH ? 1 : 0, &pol)) {
      cef_audit_record("speculation", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pol.block_hyperlink_auditing && rtype == RT_PING) {
      cef_audit_record("hyperlink-ping", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (effective_etp > 0 && rtype != RT_MAIN_FRAME &&
               is_tracker_url(url_buf, effective_etp)) {
      cef_audit_record("tracker", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pol.matrix_firewall_enabled && rtype != RT_MAIN_FRAME) {
      pb_resource_type pb_rt = PB_RES_OTHER;
      if (pb_ng_strncaseeq(url_buf, "ws://", 5) ||
          pb_ng_strncaseeq(url_buf, "wss://", 6)) {
        pb_rt = PB_RES_WEBSOCKET;
      } else {
        switch (rtype) {
        case RT_SUB_FRAME: pb_rt = PB_RES_SUB_FRAME; break;
        case RT_SCRIPT:
        case RT_WORKER:
        case RT_SHARED_WORKER:
        case RT_SERVICE_WORKER: pb_rt = PB_RES_SCRIPT; break;
        case RT_XHR: pb_rt = PB_RES_XHR; break;
        case RT_FONT_RESOURCE: pb_rt = PB_RES_FONT; break;
        case RT_MEDIA: pb_rt = PB_RES_MEDIA; break;
        case RT_IMAGE: pb_rt = PB_RES_IMAGE; break;
        case RT_STYLESHEET: pb_rt = PB_RES_STYLESHEET; break;
        default: pb_rt = PB_RES_OTHER; break;
        }
      }
      if (pb_net_matrix_should_block(init_url_buf, url_buf, pb_rt, &pol)) {
        cef_audit_record("matrix-3p", url_buf);
        pthread_mutex_lock(&tab->mu);
        tab->state.blocked_trackers++;
        pthread_mutex_unlock(&tab->mu);
        rv = RV_CANCEL;
      } else if (pb_fl_global_should_block(url_buf, init_url_buf,
                                           pb_cef_rt_to_fl_bit(rtype))) {
        cef_audit_record("filter-list", url_buf);
        pthread_mutex_lock(&tab->mu);
        tab->state.blocked_trackers++;
        pthread_mutex_unlock(&tab->mu);
        rv = RV_CANCEL;
      } else if (rtype == RT_FONT_RESOURCE &&
                 pb_net_should_block_remote_font(init_url_buf, url_buf,
                                                 PB_RES_FONT, &pol)) {
        cef_audit_record("remote-font", url_buf);
        pthread_mutex_lock(&tab->mu);
        tab->state.blocked_trackers++;
        pthread_mutex_unlock(&tab->mu);
        rv = RV_CANCEL;
      } else if (pb_image_filter_should_block_url(url_buf, img_kind, &pol)) {
        cef_audit_record("image-filter", url_buf);
        pthread_mutex_lock(&tab->mu);
        tab->state.blocked_images++;
        pthread_mutex_unlock(&tab->mu);
        rv = RV_CANCEL;
      }
    } else if (pb_fl_global_should_block(url_buf, init_url_buf,
                                         pb_cef_rt_to_fl_bit(rtype))) {
      cef_audit_record("filter-list", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (rtype == RT_FONT_RESOURCE &&
               pb_net_should_block_remote_font(init_url_buf, url_buf,
                                               PB_RES_FONT, &pol)) {
      cef_audit_record("remote-font", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else if (pb_image_filter_should_block_url(url_buf, img_kind, &pol)) {
      cef_audit_record("image-filter", url_buf);
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_images++;
      pthread_mutex_unlock(&tab->mu);
      rv = RV_CANCEL;
    } else {
      // Known-free hosts count immediately; arbitrary domains are inspected
      // by actual script source body inside resreq_get_resource_response_filter.
      if (rtype == RT_SCRIPT && pol.librejs_mode > 0 && url_buf[0] != '\0' &&
          pb_librejs_url_known_free(url_buf)) {
        pthread_mutex_lock(&tab->mu);
        tab->state.librejs_free_scripts++;
        pthread_mutex_unlock(&tab->mu);
      }
      // #5: Strip link-decoration tracking query params & unwrap bounce links.
      if (rtype == RT_MAIN_FRAME && pol.strip_tracking_params) {
        char cleaned_url[2048] = "";
        int stripped = pb_net_clean_url(url_buf, cleaned_url,
                                        sizeof(cleaned_url), &pol);
        if (stripped > 0) {
          cef_string_t cl_s = {0};
          set_cef_string(&cl_s, cleaned_url);
          request->set_url(request, &cl_s);
          cef_string_clear(&cl_s);
          snprintf(url_buf, sizeof(url_buf), "%s", cleaned_url);
          pthread_mutex_lock(&tab->mu);
          tab->state.stripped_tracking_params += stripped;
          pthread_mutex_unlock(&tab->mu);
        }
      }
      // Layer 2: HTTP Accept header negotiation for image requests so CDNs
      // serve allowed fallback formats instead of blocked ones.
      if (img_kind == PB_IMG_REQ_IMAGE) {
        char accept_buf[256] = "";
        if (pb_image_filter_build_accept(&pol, accept_buf,
                                         sizeof(accept_buf))) {
          cef_string_t k = {0}, v = {0};
          set_cef_string(&k, "Accept");
          set_cef_string(&v, accept_buf);
          request->set_header_by_name(request, &k, &v, 1);
          cef_string_clear(&k);
          cef_string_clear(&v);
        }
      }

      // HTTPS-Only Mode upgrade for top-level non-local HTTP navigations.
      if (pol.https_only && rtype == RT_MAIN_FRAME &&
          strncmp(url_buf, "http://", 7) == 0 &&
          strncmp(url_buf + 7, "localhost", 9) != 0 &&
          strncmp(url_buf + 7, "127.", 4) != 0 &&
          strncmp(url_buf + 7, "[::1]", 5) != 0) {
        char upgraded[2064] = "";
        snprintf(upgraded, sizeof(upgraded), "https://%s", url_buf + 7);
        cef_string_t up_s = {0};
        set_cef_string(&up_s, upgraded);
        request->set_url(request, &up_s);
        cef_string_clear(&up_s);
        pthread_mutex_lock(&tab->mu);
        tab->state.https_upgrades++;
        pthread_mutex_unlock(&tab->mu);
      }

      if (pol.send_dnt) {
        cef_string_t k = {0}, v = {0};
        set_cef_string(&k, "DNT");
        set_cef_string(&v, "1");
        request->set_header_by_name(request, &k, &v, 1);
        cef_string_clear(&k);
        cef_string_clear(&v);
      }
      if (pol.send_gpc) {
        cef_string_t k = {0}, v = {0};
        set_cef_string(&k, "Sec-GPC");
        set_cef_string(&v, "1");
        request->set_header_by_name(request, &k, &v, 1);
        cef_string_clear(&k);
        cef_string_clear(&v);
      }
      // #83: Inject Upgrade-Insecure-Requests: 1 on HTTP/HTTPS requests.
      if (pb_net_should_inject_upgrade_insecure(url_buf, &pol)) {
        cef_string_t k = {0}, v = {0};
        set_cef_string(&k, "Upgrade-Insecure-Requests");
        set_cef_string(&v, "1");
        request->set_header_by_name(request, &k, &v, 1);
        cef_string_clear(&k);
        cef_string_clear(&v);
      }
      if (pol.accept_languages[0] != '\0') {
        cef_string_t k = {0}, v = {0};
        set_cef_string(&k, "Accept-Language");
        set_cef_string(&v, pol.accept_languages);
        request->set_header_by_name(request, &k, &v, 1);
        cef_string_clear(&k);
        cef_string_clear(&v);
      }
      if (pol.trim_referer >= 2) {
        request->set_referrer(request, NULL, REFERRER_POLICY_NO_REFERRER);
      } else if (pol.trim_referer == 1) {
        cef_string_userfree_t ref = request->get_referrer_url(request);
        if (ref && ref->length > 0) {
          request->set_referrer(
              request, ref,
              REFERRER_POLICY_ORIGIN_ONLY_ON_TRANSITION_CROSS_ORIGIN);
        }
        if (ref)
          cef_string_userfree_free(ref);
      }

      // #6, #10, #23, #34: Strip Privacy Sandbox, high-entropy UA-CH,
      // Compression Dictionary, and X-Client-Data request headers.
      {
        cef_string_multimap_t hmap = cef_string_multimap_alloc();
        if (hmap) {
          request->get_header_map(request, hmap);
          size_t cnt = cef_string_multimap_size(hmap);
          int stripped_any = 0;
          for (size_t i = 0; i < cnt; ++i) {
            cef_string_t k = {0};
            if (cef_string_multimap_key(hmap, i, &k)) {
              char kbuf[128] = "";
              copy_cef_string_to_buf(&k, kbuf, sizeof(kbuf));
              if (pb_net_should_strip_request_header(kbuf, &pol) ||
                  pb_net_should_strip_ws_deflate_header(kbuf, &pol) ||
                  pb_net_should_strip_3p_cache_header(
                      init_url_buf, url_buf, rtype == RT_MAIN_FRAME ? 1 : 0,
                      kbuf, &pol))
                stripped_any = 1;
            }
            cef_string_clear(&k);
            if (stripped_any)
              break;
          }
          if (stripped_any) {
            cef_string_multimap_t nmap = cef_string_multimap_alloc();
            if (nmap) {
              for (size_t i = 0; i < cnt; ++i) {
                cef_string_t k = {0}, v = {0};
                if (cef_string_multimap_key(hmap, i, &k) &&
                    cef_string_multimap_value(hmap, i, &v)) {
                  char kbuf[128] = "";
                  copy_cef_string_to_buf(&k, kbuf, sizeof(kbuf));
                  if (!pb_net_should_strip_request_header(kbuf, &pol) &&
                      !pb_net_should_strip_ws_deflate_header(kbuf, &pol) &&
                      !pb_net_should_strip_3p_cache_header(
                          init_url_buf, url_buf,
                          rtype == RT_MAIN_FRAME ? 1 : 0, kbuf, &pol))
                    cef_string_multimap_append(nmap, &k, &v);
                }
                cef_string_clear(&k);
                cef_string_clear(&v);
              }
              request->set_header_map(request, nmap);
              cef_string_multimap_free(nmap);
            }
          }
          cef_string_multimap_free(hmap);
        }
      }

      // Firefox WebExtension DNR & live async blocking webRequest hooks.
      rv = pb_ext_intercept_resource_load(tab, request, callback, url_buf,
                                          rtype);
    }
  }
  if (callback)
    callback->base.release(&callback->base);
  if (request)
    request->base.release(&request->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return rv;
}

static int CEF_CALLBACK resreq_on_resource_response(
    cef_resource_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, cef_response_t *response) {
  pb_engine_tab *tab = ((pb_resreq_wrap *)self)->owner;
  if (request && response) {
    // #5: Bounce-tracking intermediary mitigation — clear cookies set by known
    // cross-site redirectors on 3xx responses.
    pb_engine_policy pol = snapshot_policy();
    int status = response->get_status(response);
    // #40: Enforce X-Content-Type-Options: nosniff on subresources.
    if (pol.force_nosniff && request->get_resource_type(request) != RT_MAIN_FRAME) {
      cef_string_t nk = {0}, nv = {0};
      set_cef_string(&nk, "X-Content-Type-Options");
      set_cef_string(&nv, "nosniff");
      response->set_header_by_name(response, &nk, &nv, 0);
      cef_string_clear(&nk);
      cef_string_clear(&nv);
    }
    // #72: Clamp unsafe-url / no-referrer-when-downgrade Referrer-Policy response headers.
    if (pol.disallow_cross_site_referrer_relax) {
      cef_string_t rk = {0};
      set_cef_string(&rk, "Referrer-Policy");
      cef_string_userfree_t rv_hdr = response->get_header_by_name(response, &rk);
      if (rv_hdr) {
        char rbuf[256] = "";
        copy_cef_string_to_buf(rv_hdr, rbuf, sizeof(rbuf));
        cef_string_userfree_free(rv_hdr);
        if (pb_net_should_clamp_referrer_header_value(rbuf, &pol)) {
          cef_string_t cv = {0};
          set_cef_string(&cv, "strict-origin-when-cross-origin");
          response->set_header_by_name(response, &rk, &cv, 1);
          cef_string_clear(&cv);
        }
      }
      cef_string_clear(&rk);
    }
    // #83: Inject defensive baseline CSP on main-frame responses omitting CSP.
    if (request->get_resource_type(request) == RT_MAIN_FRAME &&
        pol.inject_baseline_csp) {
      cef_string_t ck = {0};
      set_cef_string(&ck, "Content-Security-Policy");
      cef_string_userfree_t cur_csp = response->get_header_by_name(response, &ck);
      int has_csp = (cur_csp && cur_csp->length > 0) ? 1 : 0;
      if (cur_csp)
        cef_string_userfree_free(cur_csp);
      const char *base_csp = pb_net_baseline_csp_value(1, has_csp, &pol);
      if (base_csp) {
        cef_string_t cv = {0};
        set_cef_string(&cv, base_csp);
        response->set_header_by_name(response, &ck, &cv, 0);
        cef_string_clear(&cv);
      }
      cef_string_clear(&ck);
    }
    if (pol.block_bounce_tracking && status >= 300 && status < 400) {
      cef_string_userfree_t u = request->get_url(request);
      char url_buf[2048] = "";
      copy_cef_string_to_buf(u, url_buf, sizeof(url_buf));
      if (u)
        cef_string_userfree_free(u);
      if (pb_net_is_bounce_tracker_url(url_buf)) {
        cef_request_context_t *rctx =
            cef_request_context_get_global_context();
        if (rctx) {
          cef_cookie_manager_t *cm = rctx->get_cookie_manager(rctx, NULL);
          if (cm) {
            cef_string_t cu = {0};
            set_cef_string(&cu, url_buf);
            cm->delete_cookies(cm, &cu, NULL, NULL);
            cef_string_clear(&cu);
            cm->base.release(&cm->base);
          }
          rctx->base.base.release(&rctx->base.base);
        }
      }
    }
    pb_ext_on_resource_response(tab, request, response);
  }
  if (response)
    response->base.release(&response->base);
  if (request)
    request->base.release(&request->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return 0;
}

static void CEF_CALLBACK resreq_on_resource_load_complete(
    cef_resource_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, cef_response_t *response,
    cef_urlrequest_status_t status, int64_t received_content_length) {
  pb_engine_tab *tab = ((pb_resreq_wrap *)self)->owner;
  (void)received_content_length;
  if (request)
    pb_ext_on_resource_load_complete(tab, request, response, status);
  if (response)
    response->base.release(&response->base);
  if (request)
    request->base.release(&request->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
}

static cef_response_filter_t *CEF_CALLBACK resreq_get_resource_response_filter(
    cef_resource_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, cef_response_t *response) {
  pb_engine_tab *tab = ((pb_resreq_wrap *)self)->owner;
  cef_response_filter_t *filter = NULL;
  if (request && response) {
    pb_engine_policy pol = snapshot_policy();
    if (pb_image_filter_is_active(&pol)) {
      pb_img_req_kind img_kind =
          classify_img_req(request->get_resource_type(request));
      if (img_kind != PB_IMG_REQ_IGNORE) {
        char mime_buf[128] = "";
        cef_string_userfree_t m = response->get_mime_type(response);
        copy_cef_string_to_buf(m, mime_buf, sizeof(mime_buf));
        if (m)
          cef_string_userfree_free(m);

        char disp_buf[256] = "";
        cef_string_t dk = {0};
        set_cef_string(&dk, "Content-Disposition");
        cef_string_userfree_t dv = response->get_header_by_name(response, &dk);
        cef_string_clear(&dk);
        copy_cef_string_to_buf(dv, disp_buf, sizeof(disp_buf));
        if (dv)
          cef_string_userfree_free(dv);

        if (pb_image_filter_should_block_response(mime_buf, disp_buf, img_kind,
                                                  &pol)) {
          pthread_mutex_lock(&tab->mu);
          tab->state.blocked_images++;
          pthread_mutex_unlock(&tab->mu);
          filter = pb_create_drop_response_filter();
        }
      }
    }
    if (!filter && pol.librejs_mode > 0 &&
        request->get_resource_type(request) == RT_SCRIPT) {
      cef_string_userfree_t ru = request->get_url(request);
      char rurl[1024] = "";
      copy_cef_string_to_buf(ru, rurl, sizeof(rurl));
      if (ru)
        cef_string_userfree_free(ru);
      if (rurl[0] != '\0' && !pb_librejs_url_known_free(rurl)) {
        filter = pb_create_librejs_response_filter(
            tab, pol.librejs_mode >= 2 ? 1 : 0, rurl);
      }
    }
    if (!filter)
      filter = pb_ext_get_stream_filter(request, response);
  }
  if (response)
    response->base.release(&response->base);
  if (request)
    request->base.release(&request->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return filter;
}

static cef_resource_request_handler_t *CEF_CALLBACK
reqh_get_resource_request_handler(cef_request_handler_t *self,
                                  cef_browser_t *browser, cef_frame_t *frame,
                                  cef_request_t *request, int is_navigation,
                                  int is_download,
                                  const cef_string_t *request_initiator,
                                  int *disable_default_handling) {
  pb_engine_tab *tab = ((pb_req_wrap *)self)->owner;
  (void)is_navigation;
  (void)is_download;
  (void)request_initiator;
  (void)disable_default_handling;
  if (request)
    request->base.release(&request->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  tab_add_ref(tab);
  return &tab->resreq_handler.base;
}

// ---- cef_client_t getters --------------------------------------------------

static cef_render_handler_t *CEF_CALLBACK
client_get_render_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->render.base;
}

static cef_display_handler_t *CEF_CALLBACK
client_get_display_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->display.base;
}

static cef_load_handler_t *CEF_CALLBACK
client_get_load_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->load.base;
}

static cef_life_span_handler_t *CEF_CALLBACK
client_get_life_span_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->lifespan.base;
}

static cef_find_handler_t *CEF_CALLBACK
client_get_find_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->find_handler.base;
}

static cef_context_menu_handler_t *CEF_CALLBACK
client_get_context_menu_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->ctxmenu.base;
}

static cef_download_handler_t *CEF_CALLBACK
client_get_download_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->download_handler.base;
}

static cef_request_handler_t *CEF_CALLBACK
client_get_request_handler(cef_client_t *self) {
  pb_engine_tab *tab = ((pb_client_wrap *)self)->owner;
  tab_add_ref(tab);
  return &tab->req_handler.base;
}

static int CEF_CALLBACK client_on_process_message_received(
    cef_client_t *self, cef_browser_t *browser, cef_frame_t *frame,
    cef_process_id_t source_process, cef_process_message_t *message) {
  (void)self;
  (void)source_process;
  int handled = pb_ext_handle_ipc(browser, frame, message);
  if (message)
    message->base.release(&message->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return handled;
}

// ---- public C API ----------------------------------------------------------

int pb_engine_preinit(int argc, char **argv) {
  cef_api_hash(CEF_API_VERSION, 0);
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--software") == 0)
      g_software_mode = 1;
  }
#ifdef PB_FORCE_SOFTWARE
  g_software_mode = 1;
#endif
  init_app_singleton();
  cef_main_args_t args = {.argc = argc, .argv = argv};
  return cef_execute_process(&args, &g_app.app, NULL);
}

int pb_engine_init(int argc, char **argv, int software_rendering,
                   const char *profile_dir) {
  if (g_initialized)
    return 1;
  if (software_rendering)
    g_software_mode = 1;
  cef_api_hash(CEF_API_VERSION, 0);
  init_app_singleton();

  cef_main_args_t args = {.argc = argc, .argv = argv};
  cef_settings_t settings = {0};
  settings.size = sizeof(cef_settings_t);
  settings.no_sandbox = 1;
  settings.windowless_rendering_enabled = 1;
  settings.multi_threaded_message_loop = 0;
  settings.external_message_pump = 0;
  settings.log_severity = LOGSEVERITY_WARNING;

  char exe_path[PATH_MAX] = "";
  char exe_dir[PATH_MAX] = "";
  char locales_dir[PATH_MAX + 16] = "";
  if (resolve_exe_dir(exe_path, sizeof(exe_path), exe_dir, sizeof(exe_dir))) {
    set_cef_string(&settings.browser_subprocess_path, exe_path);
    set_cef_string(&settings.resources_dir_path, exe_dir);
    snprintf(locales_dir, sizeof(locales_dir), "%s/locales", exe_dir);
    set_cef_string(&settings.locales_dir_path, locales_dir);
  }

  g_persistent_profile = 0;
  g_engine_root_dir[0] = '\0';
  pb_engine_policy init_pol = snapshot_policy();
  if (init_pol.fp_resist_fingerprinting && init_pol.fp_spoof_timezone_utc) {
    setenv("TZ", "UTC", 1);
  }
  if (init_pol.profile_key_file[0] != '\0') {
    setenv("PB_PROFILE_KEY_FILE", init_pol.profile_key_file, 1);
  }
  if (profile_dir && profile_dir[0] != '\0') {
    char engine_cache[PATH_MAX + 32] = "";
    snprintf(g_engine_root_dir, sizeof(g_engine_root_dir), "%s/engine",
             profile_dir);
    snprintf(engine_cache, sizeof(engine_cache), "%s/engine/cache",
             profile_dir);
    mkdir(profile_dir, 0700);
    mkdir(g_engine_root_dir, 0700);
    mkdir(engine_cache, 0700);
    if (init_pol.isolate_nss_certdb) {
      // Profile-local NSS certificate DB (never share host ~/.pki/nssdb).
      char nss_dir[PATH_MAX + 32] = "";
      char xdg_data[PATH_MAX + 32] = "";
      char xdg_pki[PATH_MAX + 48] = "";
      char xdg_nss[PATH_MAX + 64] = "";
      snprintf(nss_dir, sizeof(nss_dir), "%s/nssdb", profile_dir);
      snprintf(xdg_data, sizeof(xdg_data), "%s/xdg-data", profile_dir);
      snprintf(xdg_pki, sizeof(xdg_pki), "%s/xdg-data/pki", profile_dir);
      snprintf(xdg_nss, sizeof(xdg_nss), "%s/xdg-data/pki/nssdb", profile_dir);
      mkdir(nss_dir, 0700);
      mkdir(xdg_data, 0700);
      mkdir(xdg_pki, 0700);
      mkdir(xdg_nss, 0700);
      setenv("PB_PROFILE_NSS_DIR", nss_dir, 1);
      setenv("XDG_DATA_HOME", xdg_data, 1);
    }
    set_cef_string(&settings.root_cache_path, g_engine_root_dir);
    set_cef_string(&settings.cache_path, engine_cache);
    g_persistent_profile = 1;
  } else {
    // Ephemeral per-process root_cache_path with empty cache_path (RAM-only).
    snprintf(g_root_cache_dir, sizeof(g_root_cache_dir), "/tmp/pb-cef-XXXXXX");
    if (mkdtemp(g_root_cache_dir) != NULL) {
      set_cef_string(&settings.root_cache_path, g_root_cache_dir);
      if (init_pol.isolate_nss_certdb) {
        char xdg_data[PATH_MAX + 32] = "";
        snprintf(xdg_data, sizeof(xdg_data), "%s/xdg-data", g_root_cache_dir);
        mkdir(xdg_data, 0700);
        setenv("PB_PROFILE_NSS_DIR", "none", 1);
        setenv("XDG_DATA_HOME", xdg_data, 1);
      }
    }
  }

  int ok = cef_initialize(&args, &settings, &g_app.app, NULL);
  cef_string_clear(&settings.browser_subprocess_path);
  cef_string_clear(&settings.resources_dir_path);
  cef_string_clear(&settings.locales_dir_path);
  cef_string_clear(&settings.root_cache_path);
  cef_string_clear(&settings.cache_path);

  if (ok) {
    g_initialized = 1;
    cef_string_t scheme_s = {0}, empty_s = {0};
    set_cef_string(&scheme_s, "moz-extension");
    cef_register_scheme_handler_factory(&scheme_s, &empty_s,
                                        pb_ext_get_scheme_factory());
    cef_string_clear(&scheme_s);
    pb_ext_reg_init_root(profile_dir);
    pb_ext_start_all_bg_hosts();
    if (profile_dir && profile_dir[0] != '\0') {
      char fdir[PATH_MAX];
      snprintf(fdir, sizeof(fdir), "%s/filters", profile_dir);
      pb_fl_global_load_dir(fdir);
    }
  } else
    g_persistent_profile = 0;
  return g_initialized;
}

int pb_engine_is_persistent(void) { return g_persistent_profile; }

void pb_engine_shutdown(void) {
  if (!g_initialized)
    return;
  pb_ext_shutdown_all();
  g_initialized = 0;
  for (int i = 0; i < PB_MAX_CONTAINERS; ++i) {
    if (g_container_ctx[i]) {
      g_container_ctx[i]->base.base.release(&g_container_ctx[i]->base.base);
      g_container_ctx[i] = NULL;
    }
  }
  for (int i = 0; i < 10; ++i)
    cef_do_message_loop_work();
  cef_shutdown();
}

int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count) {
  if (!out_items || max_count <= 0)
    return 0;
  pthread_mutex_lock(&g_downloads_mu);
  int n = g_download_count < max_count ? g_download_count : max_count;
  if (n > 0)
    memcpy(out_items, g_downloads, (size_t)n * sizeof(pb_engine_download_info));
  pthread_mutex_unlock(&g_downloads_mu);
  return n;
}

static void set_pref_bool(cef_preference_manager_t *pm, const char *key,
                          int val) {
  if (!pm)
    return;
  cef_value_t *v = cef_value_create();
  if (!v)
    return;
  v->set_bool(v, val ? 1 : 0);
  cef_string_t k = {0}, err = {0};
  set_cef_string(&k, key);
  pm->set_preference(pm, &k, v, &err);
  cef_string_clear(&k);
  cef_string_clear(&err);
}

static void set_pref_int(cef_preference_manager_t *pm, const char *key,
                         int val) {
  if (!pm)
    return;
  cef_value_t *v = cef_value_create();
  if (!v)
    return;
  v->set_int(v, val);
  cef_string_t k = {0}, err = {0};
  set_cef_string(&k, key);
  pm->set_preference(pm, &k, v, &err);
  cef_string_clear(&k);
  cef_string_clear(&err);
}

static void set_pref_str(cef_preference_manager_t *pm, const char *key,
                         const char *val) {
  if (!pm)
    return;
  cef_value_t *v = cef_value_create();
  if (!v)
    return;
  cef_string_t sv = {0};
  set_cef_string(&sv, val);
  v->set_string(v, &sv);
  cef_string_clear(&sv);
  cef_string_t k = {0}, err = {0};
  set_cef_string(&k, key);
  pm->set_preference(pm, &k, v, &err);
  cef_string_clear(&k);
  cef_string_clear(&err);
}

static void set_pref_proxy(cef_preference_manager_t *pm, int mode,
                           const char *server, const char *pac_url,
                           const char *bypass_list) {
  if (!pm)
    return;
  cef_dictionary_value_t *dict = cef_dictionary_value_create();
  if (!dict)
    return;
  const char *mode_str = "direct";
  if (mode == 1)
    mode_str = "auto_detect";
  else if (mode == 2)
    mode_str = "system";
  else if (mode == 3 && server && server[0] != '\0')
    mode_str = "fixed_servers";
  else if (mode == 4 && pac_url && pac_url[0] != '\0')
    mode_str = "pac_script";

  cef_string_t mk = {0}, mv = {0};
  set_cef_string(&mk, "mode");
  set_cef_string(&mv, mode_str);
  dict->set_string(dict, &mk, &mv);
  cef_string_clear(&mk);
  cef_string_clear(&mv);

  if (mode == 3 && server && server[0] != '\0') {
    cef_string_t sk = {0}, sv = {0};
    set_cef_string(&sk, "server");
    set_cef_string(&sv, server);
    dict->set_string(dict, &sk, &sv);
    cef_string_clear(&sk);
    cef_string_clear(&sv);
    if (bypass_list && bypass_list[0] != '\0') {
      cef_string_t bk = {0}, bv = {0};
      set_cef_string(&bk, "bypass_list");
      set_cef_string(&bv, bypass_list);
      dict->set_string(dict, &bk, &bv);
      cef_string_clear(&bk);
      cef_string_clear(&bv);
    }
  } else if (mode == 4 && pac_url && pac_url[0] != '\0') {
    cef_string_t pk = {0}, pv = {0};
    set_cef_string(&pk, "pac_url");
    set_cef_string(&pv, pac_url);
    dict->set_string(dict, &pk, &pv);
    cef_string_clear(&pk);
    cef_string_clear(&pv);
  }

  cef_value_t *v = cef_value_create();
  if (!v) {
    dict->base.release(&dict->base);
    return;
  }
  v->set_dictionary(v, dict);
  cef_string_t k = {0}, err = {0};
  set_cef_string(&k, "proxy");
  pm->set_preference(pm, &k, v, &err);
  cef_string_clear(&k);
  cef_string_clear(&err);
}

static void apply_prefs_to_context(cef_request_context_t *ctx,
                                   const pb_engine_policy *pol,
                                   const char *container_key) {
  if (!ctx || !pol)
    return;
  cef_preference_manager_t *pm = &ctx->base;
  set_pref_bool(pm, "enable_do_not_track", pol->send_dnt);
  set_pref_bool(pm, "enable_referrers", pol->trim_referer < 2);
  set_pref_int(pm, "profile.cookie_controls_mode",
               pol->block_third_party_cookies ? 1 : 0);
  set_pref_bool(pm, "profile.block_third_party_cookies",
                pol->block_third_party_cookies);
  set_pref_int(pm, "profile.default_content_setting_values.javascript",
               pol->javascript_enabled ? 1 : 2);
  set_pref_int(pm, "profile.default_content_setting_values.images",
               pol->image_block_all ? 2 : 1);
  const int proxied = pb_net_has_active_proxy(pol, container_key);
  set_pref_str(pm, "webrtc.ip_handling_policy",
               (pol->webrtc_disable_non_proxied_udp ||
                (pol->proxy_fail_closed && proxied))
                   ? "disable_non_proxied_udp"
                   : "default");
  // Disable Chromium network prediction / preconnect when Critique #2 is on.
  set_pref_int(pm, "net.network_prediction_options",
               pol->block_speculation_prefetch ? 2 : 0);
  // Permissions (1=Allow, 2=Block, 3=Ask)
  set_pref_int(pm, "profile.default_content_setting_values.geolocation",
               pol->perm_geolocation > 0 ? pol->perm_geolocation : 3);
  set_pref_int(pm, "profile.default_content_setting_values.media_stream_camera",
               pol->perm_camera > 0 ? pol->perm_camera : 3);
  set_pref_int(pm, "profile.default_content_setting_values.media_stream_mic",
               pol->perm_microphone > 0 ? pol->perm_microphone : 3);
  set_pref_int(pm, "profile.default_content_setting_values.notifications",
               pol->perm_notifications > 0 ? pol->perm_notifications : 2);
  set_pref_int(pm, "profile.default_content_setting_values.sound",
               pol->perm_autoplay >= 1 ? 2 : 1);
  set_pref_int(pm, "profile.default_content_setting_values.clipboard",
               pol->perm_clipboard > 0 ? pol->perm_clipboard : 3);
  // Language, fonts, and browsing accessibility
  if (pol->default_font_size >= 10 && pol->default_font_size <= 32)
    set_pref_int(pm, "webkit.webprefs.default_font_size",
                 pol->default_font_size);
  if (pol->font_monospace_size >= 9 && pol->font_monospace_size <= 28)
    set_pref_int(pm, "webkit.webprefs.default_fixed_font_size",
                 pol->font_monospace_size);
  if (pol->font_min_size >= 0 && pol->font_min_size <= 24)
    set_pref_int(pm, "webkit.webprefs.minimum_font_size", pol->font_min_size);
  if (pol->default_font_family[0] != '\0')
    set_pref_str(pm, "webkit.webprefs.fonts.standard.Zyyy",
                 pol->default_font_family);
  if (pol->font_serif[0] != '\0')
    set_pref_str(pm, "webkit.webprefs.fonts.serif.Zyyy", pol->font_serif);
  if (pol->font_sans[0] != '\0')
    set_pref_str(pm, "webkit.webprefs.fonts.sansserif.Zyyy", pol->font_sans);
  if (pol->font_monospace[0] != '\0')
    set_pref_str(pm, "webkit.webprefs.fonts.fixed.Zyyy", pol->font_monospace);
  if (pol->accept_languages[0] != '\0')
    set_pref_str(pm, "intl.accept_languages", pol->accept_languages);
  set_pref_bool(pm, "browser.enable_spellchecking", pol->spellcheck_enabled);
  set_pref_bool(pm, "settings.a11y.enable_caret_browsing", pol->caret_browsing);
  // Network Settings: live per-container or global Proxy & DNS-over-HTTPS (#4)
  const char *cproxy = pb_net_container_proxy_rule(pol, container_key);
  if (cproxy && cproxy[0] != '\0') {
    if (pb_ng_strcaseeq(cproxy, "direct")) {
      set_pref_proxy(pm, 0, "", "", "");
    } else {
      set_pref_proxy(pm, 3, cproxy, "",
                     pol->proxy_fail_closed ? "" : pol->proxy_bypass_list);
    }
  } else {
    set_pref_proxy(pm, pol->proxy_mode, pol->proxy_server, pol->proxy_pac_url,
                   pol->proxy_bypass_list);
  }
  const char *doh_str =
      pol->doh_mode == 3 ? "secure" : (pol->doh_mode >= 1 ? "automatic" : "off");
  set_pref_str(pm, "dns_over_https.mode", doh_str);
  if (pol->doh_mode >= 2 && pol->doh_template[0] != '\0')
    set_pref_str(pm, "dns_over_https.templates", pol->doh_template);
  else
    set_pref_str(pm, "dns_over_https.templates", "");
}

void pb_engine_apply_policy(const pb_engine_policy *policy) {
  if (!policy)
    return;
  pthread_mutex_lock(&g_policy_mu);
  g_policy = *policy;
  pthread_mutex_unlock(&g_policy_mu);
  if (!g_initialized)
    return;
  cef_request_context_t *global_ctx = cef_request_context_get_global_context();
  if (global_ctx) {
    apply_prefs_to_context(global_ctx, policy, NULL);
    global_ctx->base.base.release(&global_ctx->base.base);
  }
  for (int i = 0; i < PB_MAX_CONTAINERS; ++i) {
    if (g_container_ctx[i])
      apply_prefs_to_context(g_container_ctx[i], policy, g_container_names[i]);
  }
}

static void clear_context_cookies(cef_request_context_t *ctx) {
  if (!ctx)
    return;
  cef_cookie_manager_t *cm = ctx->get_cookie_manager(ctx, NULL);
  if (cm) {
    cm->delete_cookies(cm, NULL, NULL, NULL);
    cm->base.release(&cm->base);
  }
}

static cef_request_context_t *acquire_container_context(
    const char *container_key);

static void clear_container_by_index(int idx) {
  if (idx < 0 || idx >= PB_MAX_CONTAINERS)
    return;
  if (g_container_ctx[idx]) {
    clear_context_cookies(g_container_ctx[idx]);
    return;
  }
  // If persistent container storage already exists on disk from a prior
  // session, instantiate its context on demand so cookies are genuinely wiped.
  if (g_persistent_profile && g_engine_root_dir[0] != '\0') {
    char one_dir[PATH_MAX + 64] = "";
    snprintf(one_dir, sizeof(one_dir), "%s/container-%s", g_engine_root_dir,
             g_container_names[idx]);
    struct stat st;
    if (stat(one_dir, &st) == 0) {
      cef_request_context_t *ctx =
          acquire_container_context(g_container_names[idx]);
      if (ctx) {
        clear_context_cookies(ctx);
        ctx->base.base.release(&ctx->base.base);
      }
    }
  }
}

void pb_engine_clear_cookies(const char *container_key) {
  if (!g_initialized)
    return;
  if (!container_key || container_key[0] == '\0' ||
      strcmp(container_key, "all") == 0) {
    cef_request_context_t *global_ctx = cef_request_context_get_global_context();
    if (global_ctx) {
      clear_context_cookies(global_ctx);
      global_ctx->base.base.release(&global_ctx->base.base);
    }
    for (int i = 0; i < PB_MAX_CONTAINERS; ++i)
      clear_container_by_index(i);
    return;
  }
  for (int i = 0; i < PB_MAX_CONTAINERS; ++i) {
    if (strcmp(container_key, g_container_names[i]) == 0) {
      clear_container_by_index(i);
      return;
    }
  }
}

void pb_engine_clear_cache(void) {
  const char *root = g_engine_root_dir[0] ? g_engine_root_dir : g_root_cache_dir;
  if (!root || root[0] == '\0')
    return;
  static const char *const kSubdirs[] = {"Default/Cache/Cache_Data",
                                         "Default/Code Cache/js",
                                         "Default/GPUCache",
                                         "Default/GrShaderCache"};
  for (size_t i = 0; i < sizeof(kSubdirs) / sizeof(kSubdirs[0]); ++i) {
    char p[PATH_MAX + 128];
    snprintf(p, sizeof(p), "%s/%s/index", root, kSubdirs[i]);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/data_0", root, kSubdirs[i]);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/data_1", root, kSubdirs[i]);
    unlink(p);
  }
}

void pb_engine_rotate_fingerprint_seed(void) {
  static atomic_uint_fast64_t seq = 1;
  uint64_t s = ((uint64_t)time(NULL) * 0x9E3779B97F4A7C15ULL) ^
               ((uint64_t)atomic_fetch_add(&seq, 1) * 0xBF58476D1CE4E5B9ULL) ^
               ((uint64_t)(uintptr_t)&g_policy);
  if (s == 0)
    s = 0x50425F46505F5344ULL;
  pthread_mutex_lock(&g_policy_mu);
  g_policy.fingerprint_seed = s;
  pthread_mutex_unlock(&g_policy_mu);
  pb_tls_tofu_clear();
}

int pb_engine_reload_filters(const char *filters_dir) {
  return (int)pb_fl_global_load_dir(filters_dir);
}

int pb_engine_filter_rule_count(void) {
  return (int)pb_fl_global_rule_count();
}

int pb_engine_get_audit_log(pb_engine_audit_entry *out_entries, int max_count) {
  if (!out_entries || max_count <= 0)
    return 0;
  pb_net_audit_entry tmp[PB_NET_AUDIT_CAP];
  int cap = max_count < PB_NET_AUDIT_CAP ? max_count : PB_NET_AUDIT_CAP;
  pthread_mutex_lock(&g_audit_mu);
  int n = pb_net_audit_copy_recent(&g_audit_ring, tmp, cap);
  pthread_mutex_unlock(&g_audit_mu);
  for (int i = 0; i < n; ++i) {
    out_entries[i].seq = tmp[i].seq;
    snprintf(out_entries[i].reason, sizeof(out_entries[i].reason), "%s",
             tmp[i].reason);
    snprintf(out_entries[i].host, sizeof(out_entries[i].host), "%s",
             tmp[i].host);
  }
  return n;
}

void pb_engine_clear_audit_log(void) {
  pthread_mutex_lock(&g_audit_mu);
  pb_net_audit_clear_ring(&g_audit_ring);
  pthread_mutex_unlock(&g_audit_mu);
}

static cef_request_context_t *acquire_container_context(
    const char *container_key) {
  if (!container_key || container_key[0] == '\0' ||
      strcmp(container_key, "none") == 0)
    return NULL;
  int idx = -1;
  for (int i = 0; i < PB_MAX_CONTAINERS; ++i) {
    if (strcmp(container_key, g_container_names[i]) == 0) {
      idx = i;
      break;
    }
  }
  if (idx < 0)
    return NULL;
  if (!g_container_ctx[idx]) {
    cef_request_context_settings_t rcs = {0};
    rcs.size = sizeof(cef_request_context_settings_t);
    if (g_persistent_profile && g_engine_root_dir[0] != '\0') {
      // Chromium ProfileManager requires profile paths to be direct children
      // of root_cache_path (engine/container-<name>, not nested subdirs).
      char one_dir[PATH_MAX + 64] = "";
      snprintf(one_dir, sizeof(one_dir), "%s/container-%s", g_engine_root_dir,
               g_container_names[idx]);
      mkdir(one_dir, 0700);
      set_cef_string(&rcs.cache_path, one_dir);
    }
    g_container_ctx[idx] = cef_request_context_create_context(&rcs, NULL);
    cef_string_clear(&rcs.cache_path);
    if (g_container_ctx[idx]) {
      cef_string_t scheme_s = {0}, empty_s = {0};
      set_cef_string(&scheme_s, "moz-extension");
      g_container_ctx[idx]->register_scheme_handler_factory(
          g_container_ctx[idx], &scheme_s, &empty_s,
          pb_ext_get_scheme_factory());
      cef_string_clear(&scheme_s);
      pb_engine_policy pol = snapshot_policy();
      apply_prefs_to_context(g_container_ctx[idx], &pol, g_container_names[idx]);
    }
  }
  if (g_container_ctx[idx])
    g_container_ctx[idx]->base.base.add_ref(&g_container_ctx[idx]->base.base);
  return g_container_ctx[idx];
}

void pb_engine_pump(void) {
  if (g_initialized)
    cef_do_message_loop_work();
}

int pb_engine_is_live(void) { return g_initialized; }

const char *pb_engine_backend_name(void) {
  return g_initialized ? "CEF " CEF_VERSION " (OSR)" : "stub (CEF inactive)";
}

static cef_browser_t *acquire_browser(pb_engine_tab *tab) {
  if (!tab)
    return NULL;
  pthread_mutex_lock(&tab->mu);
  cef_browser_t *b = tab->browser;
  if (b)
    b->base.add_ref(&b->base);
  pthread_mutex_unlock(&tab->mu);
  return b;
}

pb_engine_tab *pb_engine_tab_create(const char *url, int width, int height,
                                    const char *container_key) {
  if (!g_initialized)
    return NULL;
  pb_engine_tab *tab = (pb_engine_tab *)calloc(1, sizeof(pb_engine_tab));
  if (!tab)
    return NULL;

  atomic_init(&tab->ref_count, 1);
  pthread_mutex_init(&tab->mu, NULL);
  tab->view_w = width > 0 ? width : 1280;
  tab->view_h = height > 0 ? height : 680;

  tab->client.owner = tab;
  tab->client.base.base.size = sizeof(cef_client_t);
  tab->client.base.base.add_ref = client_add_ref;
  tab->client.base.base.release = client_release;
  tab->client.base.base.has_one_ref = client_has_one;
  tab->client.base.base.has_at_least_one_ref = client_has_any;
  tab->client.base.get_render_handler = client_get_render_handler;
  tab->client.base.get_display_handler = client_get_display_handler;
  tab->client.base.get_load_handler = client_get_load_handler;
  tab->client.base.get_life_span_handler = client_get_life_span_handler;
  tab->client.base.get_find_handler = client_get_find_handler;
  tab->client.base.get_context_menu_handler = client_get_context_menu_handler;
  tab->client.base.get_download_handler = client_get_download_handler;
  tab->client.base.get_request_handler = client_get_request_handler;
  tab->client.base.on_process_message_received =
      client_on_process_message_received;

  tab->render.owner = tab;
  tab->render.base.base.size = sizeof(cef_render_handler_t);
  tab->render.base.base.add_ref = render_add_ref;
  tab->render.base.base.release = render_release;
  tab->render.base.base.has_one_ref = render_has_one;
  tab->render.base.base.has_at_least_one_ref = render_has_any;
  tab->render.base.get_view_rect = render_get_view_rect;
  tab->render.base.get_screen_info = render_get_screen_info;
  tab->render.base.on_paint = render_on_paint;

  tab->display.owner = tab;
  tab->display.base.base.size = sizeof(cef_display_handler_t);
  tab->display.base.base.add_ref = display_add_ref;
  tab->display.base.base.release = display_release;
  tab->display.base.base.has_one_ref = display_has_one;
  tab->display.base.base.has_at_least_one_ref = display_has_any;
  tab->display.base.on_address_change = display_on_address_change;
  tab->display.base.on_title_change = display_on_title_change;
  tab->display.base.on_status_message = display_on_status_message;
  tab->display.base.on_favicon_urlchange = display_on_favicon_urlchange;
  tab->display.base.on_cursor_change = display_on_cursor_change;

  tab->load.owner = tab;
  tab->load.base.base.size = sizeof(cef_load_handler_t);
  tab->load.base.base.add_ref = load_add_ref;
  tab->load.base.base.release = load_release;
  tab->load.base.base.has_one_ref = load_has_one;
  tab->load.base.base.has_at_least_one_ref = load_has_any;
  tab->load.base.on_loading_state_change = load_on_loading_state_change;
  tab->load.base.on_load_start = load_on_load_start;
  tab->load.base.on_load_end = load_on_load_end;

  tab->lifespan.owner = tab;
  tab->lifespan.base.base.size = sizeof(cef_life_span_handler_t);
  tab->lifespan.base.base.add_ref = lifespan_add_ref;
  tab->lifespan.base.base.release = lifespan_release;
  tab->lifespan.base.base.has_one_ref = lifespan_has_one;
  tab->lifespan.base.base.has_at_least_one_ref = lifespan_has_any;
  tab->lifespan.base.on_before_popup = lifespan_on_before_popup;
  tab->lifespan.base.on_after_created = lifespan_on_after_created;
  tab->lifespan.base.on_before_close = lifespan_on_before_close;

  tab->find_handler.owner = tab;
  tab->find_handler.base.base.size = sizeof(cef_find_handler_t);
  tab->find_handler.base.base.add_ref = findh_add_ref;
  tab->find_handler.base.base.release = findh_release;
  tab->find_handler.base.base.has_one_ref = findh_has_one;
  tab->find_handler.base.base.has_at_least_one_ref = findh_has_any;
  tab->find_handler.base.on_find_result = find_on_result;

  tab->ctxmenu.owner = tab;
  tab->ctxmenu.base.base.size = sizeof(cef_context_menu_handler_t);
  tab->ctxmenu.base.base.add_ref = ctxmenu_add_ref;
  tab->ctxmenu.base.base.release = ctxmenu_release;
  tab->ctxmenu.base.base.has_one_ref = ctxmenu_has_one;
  tab->ctxmenu.base.base.has_at_least_one_ref = ctxmenu_has_any;
  tab->ctxmenu.base.run_context_menu = ctx_run_context_menu;

  tab->download_handler.owner = tab;
  tab->download_handler.base.base.size = sizeof(cef_download_handler_t);
  tab->download_handler.base.base.add_ref = downloadh_add_ref;
  tab->download_handler.base.base.release = downloadh_release;
  tab->download_handler.base.base.has_one_ref = downloadh_has_one;
  tab->download_handler.base.base.has_at_least_one_ref = downloadh_has_any;
  tab->download_handler.base.can_download = download_can_download;
  tab->download_handler.base.on_before_download = download_on_before_download;
  tab->download_handler.base.on_download_updated = download_on_download_updated;

  tab->req_handler.owner = tab;
  tab->req_handler.base.base.size = sizeof(cef_request_handler_t);
  tab->req_handler.base.base.add_ref = reqh_add_ref;
  tab->req_handler.base.base.release = reqh_release;
  tab->req_handler.base.base.has_one_ref = reqh_has_one;
  tab->req_handler.base.base.has_at_least_one_ref = reqh_has_any;
  tab->req_handler.base.get_resource_request_handler =
      reqh_get_resource_request_handler;

  tab->resreq_handler.owner = tab;
  tab->resreq_handler.base.base.size = sizeof(cef_resource_request_handler_t);
  tab->resreq_handler.base.base.add_ref = resreq_add_ref;
  tab->resreq_handler.base.base.release = resreq_release;
  tab->resreq_handler.base.base.has_one_ref = resreq_has_one;
  tab->resreq_handler.base.base.has_at_least_one_ref = resreq_has_any;
  tab->resreq_handler.base.on_before_resource_load =
      resreq_on_before_resource_load;
  tab->resreq_handler.base.on_resource_response =
      resreq_on_resource_response;
  tab->resreq_handler.base.get_resource_response_filter =
      resreq_get_resource_response_filter;
  tab->resreq_handler.base.on_resource_load_complete =
      resreq_on_resource_load_complete;

  cef_window_info_t win_info = {0};
  win_info.size = sizeof(cef_window_info_t);
  win_info.windowless_rendering_enabled = 1;
  win_info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;

  pb_engine_policy pol = snapshot_policy();
  cef_browser_settings_t bsettings = {0};
  bsettings.size = sizeof(cef_browser_settings_t);
  bsettings.windowless_frame_rate = 60;
  bsettings.background_color = 0xFFFFFFFFu;
#if PB_ENABLE_JS
  bsettings.javascript =
      pol.javascript_enabled ? STATE_ENABLED : STATE_DISABLED;
#else
  bsettings.javascript = STATE_DISABLED;
#endif
  if (pol.default_font_size >= 10 && pol.default_font_size <= 32)
    bsettings.default_font_size = pol.default_font_size;
  if (pol.font_monospace_size >= 9 && pol.font_monospace_size <= 28)
    bsettings.default_fixed_font_size = pol.font_monospace_size;
  if (pol.font_min_size >= 0 && pol.font_min_size <= 24)
    bsettings.minimum_font_size = pol.font_min_size;
  if (pol.default_font_family[0] != '\0')
    set_cef_string(&bsettings.standard_font_family, pol.default_font_family);
  if (pol.font_serif[0] != '\0')
    set_cef_string(&bsettings.serif_font_family, pol.font_serif);
  if (pol.font_sans[0] != '\0')
    set_cef_string(&bsettings.sans_serif_font_family, pol.font_sans);
  if (pol.font_monospace[0] != '\0')
    set_cef_string(&bsettings.fixed_font_family, pol.font_monospace);

  cef_string_t cef_url = {0};
  set_cef_string(&cef_url, url && url[0] ? url : "about:blank");

  cef_request_context_t *req_ctx = acquire_container_context(container_key);
  tab_add_ref(tab); // CEF takes ownership of the client reference
  cef_browser_t *created = cef_browser_host_create_browser_sync(
      &win_info, &tab->client.base, &cef_url, &bsettings, NULL, req_ctx);
  cef_string_clear(&cef_url);
  cef_string_clear(&bsettings.standard_font_family);
  cef_string_clear(&bsettings.serif_font_family);
  cef_string_clear(&bsettings.sans_serif_font_family);
  cef_string_clear(&bsettings.fixed_font_family);

  if (!created) {
    tab_release(tab);
    return NULL;
  }
  // on_after_created already stored a reference; release the extra returned ref.
  created->base.release(&created->base);
  pb_ext_register_live_tab(tab);
  return tab;
}

void pb_engine_tab_destroy(pb_engine_tab *tab) {
  if (!tab)
    return;
  pb_ext_unregister_live_tab(tab);
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    cef_browser_host_t *host = b->get_host(b);
    if (host) {
      host->close_browser(host, 1);
      host->base.release(&host->base);
    }
    b->base.release(&b->base);
  }
  tab_release(tab);
}

void pb_engine_tab_resize(pb_engine_tab *tab, int width, int height) {
  if (!tab || width <= 0 || height <= 0)
    return;
  int changed = 0;
  pthread_mutex_lock(&tab->mu);
  if (tab->view_w != width || tab->view_h != height) {
    tab->view_w = width;
    tab->view_h = height;
    changed = 1;
  }
  pthread_mutex_unlock(&tab->mu);
  if (!changed)
    return;
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    cef_browser_host_t *host = b->get_host(b);
    if (host) {
      host->was_resized(host);
      host->base.release(&host->base);
    }
    b->base.release(&b->base);
  }
}

void pb_engine_tab_set_background(pb_engine_tab *tab, int hidden, int freeze) {
  (void)freeze;
  if (!tab)
    return;
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    cef_browser_host_t *host = b->get_host(b);
    if (host) {
      host->was_hidden(host, hidden ? 1 : 0);
      host->base.release(&host->base);
    }
    b->base.release(&b->base);
  }
}

void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url) {
  if (!tab || !url)
    return;
  pthread_mutex_lock(&tab->mu);
  tab->last_favicon_url[0] = '\0';
  pthread_mutex_unlock(&tab->mu);
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_frame_t *frame = b->get_main_frame(b);
  if (frame) {
    cef_string_t cef_url = {0};
    set_cef_string(&cef_url, url);
    frame->load_url(frame, &cef_url);
    cef_string_clear(&cef_url);
    frame->base.release(&frame->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_go_back(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    b->go_back(b);
    b->base.release(&b->base);
  }
}

void pb_engine_tab_go_forward(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    b->go_forward(b);
    b->base.release(&b->base);
  }
}

void pb_engine_tab_reload(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    b->reload(b);
    b->base.release(&b->base);
  }
}

void pb_engine_tab_stop_load(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (b) {
    b->stop_load(b);
    b->base.release(&b->base);
  }
}

void pb_engine_tab_copy(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_frame_t *frame = b->get_focused_frame(b);
  if (!frame)
    frame = b->get_main_frame(b);
  if (frame) {
    frame->copy(frame);
    frame->base.release(&frame->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_paste(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_frame_t *frame = b->get_focused_frame(b);
  if (!frame)
    frame = b->get_main_frame(b);
  if (frame) {
    frame->paste(frame);
    frame->base.release(&frame->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_select_all(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_frame_t *frame = b->get_focused_frame(b);
  if (!frame)
    frame = b->get_main_frame(b);
  if (frame) {
    frame->select_all(frame);
    frame->base.release(&frame->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_set_zoom(pb_engine_tab *tab, int zoom_percent) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    double ratio = (double)(zoom_percent > 10 ? zoom_percent : 100) / 100.0;
    double level = log(ratio) / log(1.2);
    host->set_zoom_level(host, level);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_find(pb_engine_tab *tab, const char *query, int forward,
                        int match_case, int find_next) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    cef_string_t text = {0};
    set_cef_string(&text, query ? query : "");
    host->find(host, &text, forward ? 1 : 0, match_case ? 1 : 0,
               find_next ? 1 : 0);
    cef_string_clear(&text);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_stop_find(pb_engine_tab *tab) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    host->stop_finding(host, 1);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

#define PB_CEF_MOD_CONTROL (1u << 2)
#define PB_CEF_MOD_ALT (1u << 3)
#define PB_CEF_MOD_LEFT_MOUSE (1u << 4)
#define PB_CEF_MOD_MIDDLE_MOUSE (1u << 5)
#define PB_CEF_MOD_RIGHT_MOUSE (1u << 6)
#define PB_CEF_MOD_COMMAND (1u << 7)

void pb_engine_tab_mouse_move(pb_engine_tab *tab, int x, int y, int leave) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  uint32_t mods = 0;
  pthread_mutex_lock(&tab->mu);
  mods = tab->mouse_buttons;
  pthread_mutex_unlock(&tab->mu);
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    cef_mouse_event_t ev = {.x = x, .y = y, .modifiers = mods};
    host->send_mouse_move_event(host, &ev, leave ? 1 : 0);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_mouse_button(pb_engine_tab *tab, int x, int y, int button,
                                int mouse_up, int click_count) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  // SDL3 / skiff button numbering: 1 = left, 2 = middle, 3 = right.
  cef_mouse_button_type_t mbt = MBT_LEFT;
  uint32_t bit = PB_CEF_MOD_LEFT_MOUSE;
  if (button == 2) {
    mbt = MBT_MIDDLE;
    bit = PB_CEF_MOD_MIDDLE_MOUSE;
  } else if (button == 3) {
    mbt = MBT_RIGHT;
    bit = PB_CEF_MOD_RIGHT_MOUSE;
  }
  pthread_mutex_lock(&tab->mu);
  if (mouse_up)
    tab->mouse_buttons &= ~bit;
  else
    tab->mouse_buttons |= bit;
  uint32_t mods = tab->mouse_buttons;
  pthread_mutex_unlock(&tab->mu);
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    if (!mouse_up)
      host->set_focus(host, 1);
    cef_mouse_event_t ev = {.x = x, .y = y, .modifiers = mods};
    host->send_mouse_click_event(host, &ev, mbt, mouse_up ? 1 : 0,
                                 click_count > 0 ? click_count : 1);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_mouse_wheel(pb_engine_tab *tab, int x, int y, int dx,
                               int dy) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    cef_mouse_event_t ev = {.x = x, .y = y, .modifiers = 0};
    host->send_mouse_wheel_event(host, &ev, dx, dy);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_key(pb_engine_tab *tab, int windows_vk, uint32_t mods,
                       int is_down) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    cef_key_event_t ev = {0};
    ev.size = sizeof(cef_key_event_t);
    ev.type = is_down ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
    ev.modifiers = mods;
    ev.windows_key_code = windows_vk;
    ev.native_key_code = windows_vk;
    host->send_key_event(host, &ev);
    if (is_down && windows_vk == 0x0D &&
        (mods & (PB_CEF_MOD_CONTROL | PB_CEF_MOD_ALT | PB_CEF_MOD_COMMAND)) ==
            0) {
      cef_key_event_t ch = {0};
      ch.size = sizeof(cef_key_event_t);
      ch.type = KEYEVENT_CHAR;
      ch.modifiers = mods;
      ch.windows_key_code = 0x0D;
      ch.native_key_code = 0x0D;
      ch.character = 0x0D;
      ch.unmodified_character = 0x0D;
      host->send_key_event(host, &ch);
    }
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

void pb_engine_tab_char(pb_engine_tab *tab, uint32_t codepoint) {
  cef_browser_t *b = acquire_browser(tab);
  if (!b)
    return;
  cef_browser_host_t *host = b->get_host(b);
  if (host) {
    cef_key_event_t ev = {0};
    ev.size = sizeof(cef_key_event_t);
    ev.type = KEYEVENT_CHAR;
    ev.windows_key_code = (int)codepoint;
    ev.character = (char16_t)codepoint;
    ev.unmodified_character = (char16_t)codepoint;
    host->send_key_event(host, &ev);
    host->base.release(&host->base);
  }
  b->base.release(&b->base);
}

int pb_engine_tab_poll(pb_engine_tab *tab, pb_engine_tab_state *out_state) {
  if (!tab || !out_state)
    return 0;
  pthread_mutex_lock(&tab->mu);
  *out_state = tab->state;
  pthread_mutex_unlock(&tab->mu);
  return 1;
}

int pb_engine_tab_copy_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                            size_t dst_bytes, int *out_w, int *out_h,
                            uint64_t *out_rev) {
  if (!tab || !dst_rgba)
    return 0;
  pthread_mutex_lock(&tab->mu);
  const int w = tab->state.width;
  const int h = tab->state.height;
  const size_t need = (w > 0 && h > 0) ? (size_t)w * (size_t)h * 4u : 0u;
  if (need == 0u || !tab->rgba || need > dst_bytes) {
    pthread_mutex_unlock(&tab->mu);
    return 0;
  }
  memcpy(dst_rgba, tab->rgba, need);
  if (out_w)
    *out_w = w;
  if (out_h)
    *out_h = h;
  if (out_rev)
    *out_rev = tab->state.frame_rev;
  pthread_mutex_unlock(&tab->mu);
  return 1;
}

int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                                    size_t dst_bytes, int *out_w, int *out_h,
                                    uint64_t *out_rev) {
  if (!tab || !dst_rgba)
    return 0;
  pthread_mutex_lock(&tab->mu);
  const int w = tab->state.favicon_w;
  const int h = tab->state.favicon_h;
  const size_t need = (w > 0 && h > 0) ? (size_t)w * (size_t)h * 4u : 0u;
  if (need == 0u || !tab->favicon_rgba || need > dst_bytes) {
    pthread_mutex_unlock(&tab->mu);
    return 0;
  }
  memcpy(dst_rgba, tab->favicon_rgba, need);
  if (out_w)
    *out_w = w;
  if (out_h)
    *out_h = h;
  if (out_rev)
    *out_rev = tab->state.favicon_rev;
  pthread_mutex_unlock(&tab->mu);
  return 1;
}

void pb_engine_get_caps(pb_engine_caps *out_caps) {
  if (!out_caps)
    return;
  memset(out_caps, 0, sizeof(*out_caps));
  out_caps->flags = PB_CAP_LIVE_WEB | PB_CAP_TLS;
#if PB_ENABLE_JS
  out_caps->flags |= PB_CAP_JS_ENGINE;
#endif
#if PB_ENABLE_EXTENSIONS
  out_caps->flags |= PB_CAP_EXTENSIONS;
#endif
#if PB_ENABLE_IMAGE_FILTER
  out_caps->flags |= PB_CAP_IMAGE_FILTER;
#endif
#if PB_ENABLE_CONTAINERS
  out_caps->flags |= PB_CAP_CONTAINERS;
#endif
  snprintf(out_caps->engine_id, sizeof(out_caps->engine_id), "cef-chromium-150");
#if PB_ENABLE_JS
  snprintf(out_caps->js_engine, sizeof(out_caps->js_engine), "V8 (Chromium 150)");
#else
  snprintf(out_caps->js_engine, sizeof(out_caps->js_engine), "Disabled (JS-off build)");
#endif
  snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend), "BoringSSL (Chromium)");
}

#if PB_ENABLE_EXTENSIONS
#include "pb_ext_cef.h"
#else
void pb_engine_tab_set_app_id(pb_engine_tab *tab, uint64_t app_tab_id) { (void)tab; (void)app_tab_id; }
int pb_engine_ext_install(const char *s, char *u, size_t uc, char *e, size_t ec) {
  (void)s; if (u && uc) u[0] = '\0';
  if (e && ec) snprintf(e, ec, "Extensions disabled in this build");
  return 0;
}
int pb_engine_ext_set_enabled(const char *u, int en) { (void)u; (void)en; return 0; }
int pb_engine_ext_remove(const char *u) { (void)u; return 0; }
int pb_engine_ext_list(pb_engine_ext_info *o, int m) { (void)o; (void)m; return 0; }
int pb_engine_ext_copy_icon_rgba(const char *u, uint8_t *d, size_t db, int *w, int *h, uint64_t *r) { (void)u; (void)d; (void)db; (void)w; (void)h; (void)r; return 0; }
int pb_engine_ext_list_menus(pb_engine_ext_menu_item *o, int m) { (void)o; (void)m; return 0; }
void pb_engine_ext_click_menu(const char *u, const char *m, uint64_t t, const char *p, const char *l, const char *s) { (void)u; (void)m; (void)t; (void)p; (void)l; (void)s; }
void pb_engine_ext_sync_tabs(const char *j) { (void)j; }
void pb_engine_ext_sync_bookmarks(const char *j) { (void)j; }
void pb_engine_ext_sync_history(const char *j) { (void)j; }
int pb_engine_ext_poll_action(char *o, size_t c) { if (o && c) o[0] = '\0'; return 0; }
void pb_engine_ext_trigger_action(const char *u, uint64_t t) { (void)u; (void)t; }
int pb_engine_ext_popup_open(const char *u, int w, int h) { (void)u; (void)w; (void)h; return 0; }
void pb_engine_ext_popup_close(void) {}
int pb_engine_ext_popup_poll(int *w, int *h, uint64_t *r) { (void)w; (void)h; (void)r; return 0; }
int pb_engine_ext_popup_copy_rgba(uint8_t *d, size_t db, int *w, int *h, uint64_t *r) { (void)d; (void)db; (void)w; (void)h; (void)r; return 0; }
void pb_engine_ext_popup_mouse_move(int x, int y, int l) { (void)x; (void)y; (void)l; }
void pb_engine_ext_popup_mouse_button(int x, int y, int b, int u, int c) { (void)x; (void)y; (void)b; (void)u; (void)c; }
void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy) { (void)x; (void)y; (void)dx; (void)dy; }
void pb_engine_ext_popup_key(int vk, uint32_t m, int d) { (void)vk; (void)m; (void)d; }
void pb_engine_ext_popup_char(uint32_t cp) { (void)cp; }
#endif
