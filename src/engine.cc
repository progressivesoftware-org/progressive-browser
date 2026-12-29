// SPDX-License-Identifier: AGPL-3.0-only
// pb.engine: C++26 module wrapper over the pure-C pb_engine_capi.h ABI
// (Chromium/CEF OSR in Stage 1a, custom ungoogled content/ in Stage 1b).
module;
#include "engine/pb_engine_capi.h"

export module pb.engine;

import std;
import pb.core;

export namespace pb::engine {

struct viewport_size {
  int width = 0;
  int height = 0;
  float scale = 1.0f;
  friend constexpr bool operator==(viewport_size, viewport_size) = default;
};

struct tab_snapshot {
  std::uint64_t frame_rev = 0;
  int width = 0;
  int height = 0;
  bool loading = false;
  bool can_go_back = false;
  bool can_go_forward = false;
  int find_count = 0;
  int find_active = 0;
  int cursor_type = 0;
  int blocked_trackers = 0;
  int blocked_images = 0;
  int blocked_popups = 0;
  int https_upgrades = 0;
  int blocked_local_requests = 0;
  int stripped_tracking_params = 0;
  int librejs_free_scripts = 0;
  int librejs_blocked_scripts = 0;
  std::uint64_t favicon_rev = 0;
  int favicon_w = 0;
  int favicon_h = 0;
  std::uint64_t context_menu_rev = 0;
  int ctx_x = 0;
  int ctx_y = 0;
  bool ctx_is_editable = false;
  bool ctx_has_selection = false;
  std::uint64_t popup_rev = 0;
  std::string title;
  std::string url;
  std::string status;
  std::string ctx_link_url;
  std::string ctx_selection;
  std::string popup_url;
  std::string tls_version;
  std::string tls_cipher;
  std::string tls_subject;
  std::string tls_issuer;
  std::string tls_fingerprint;
};

struct download_snapshot {
  std::uint32_t id = 0;
  int percent = 0;
  bool in_progress = false;
  bool complete = false;
  bool canceled = false;
  std::int64_t received_bytes = 0;
  std::int64_t total_bytes = 0;
  std::string filename;
  std::string full_path;
  std::string url;
};

struct engine_policy {
  int tracking_protection = 1;
  bool block_tracking_content = true;
  bool https_only = false;
  bool send_dnt = true;
  bool send_gpc = true;
  int trim_referer = 1;
  bool block_third_party_cookies = true;
  bool block_hyperlink_auditing = true;
  bool javascript_enabled = true;
  bool webrtc_disable_non_proxied_udp = true;
  bool block_popups = true;
  bool downloads_always_ask = false;
  std::string downloads_dir = "~/Downloads";
  std::string default_font_family = "Sans-serif";
  int default_font_size = 16;
  std::string font_serif = "DejaVu Serif";
  std::string font_sans = "DejaVu Sans";
  std::string font_monospace = "DejaVu Sans Mono";
  int font_monospace_size = 13;
  int font_min_size = 0;
  std::string accept_languages = "en-US,en";
  bool spellcheck_enabled = true;
  bool caret_browsing = false;
  bool smooth_scroll = true;
  int proxy_mode = 0;
  std::string proxy_server;
  std::string proxy_pac_url;
  std::string proxy_bypass_list;
  int doh_mode = 1;
  std::string doh_template = "https://mozilla.cloudflare-dns.com/dns-query";
  int perm_geolocation = 3;
  int perm_camera = 3;
  int perm_microphone = 3;
  int perm_notifications = 2;
  int perm_autoplay = 1;
  int perm_clipboard = 3;
  bool isolate_nss_certdb = true;
  bool fp_resist_fingerprinting = true;
  bool fp_canvas_noise = true;
  bool fp_webgl_mask = true;
  bool fp_audio_noise = true;
  bool fp_cap_hardware = true;
  bool fp_spoof_timezone_utc = false;
  bool image_block_all = false;
  bool image_block_webp = false;
  bool image_block_avif = false;
  bool image_block_gif = false;
  bool image_block_svg = false;
  bool image_block_png = false;
  bool image_block_jpeg = false;
  bool image_block_bmp_ico = false;
  bool image_filter_strip_accept = true;
  std::string image_blocked_extensions;
  bool block_local_network_access = true;
  bool block_speculation_prefetch = true;
  bool harden_tls_hsts_altsvc = true;
  bool proxy_fail_closed = true;
  bool strip_tracking_params = true;
  bool block_bounce_tracking = true;
  std::string container_proxy_personal;
  std::string container_proxy_work;
  std::string container_proxy_banking;
  std::string container_proxy_shopping;
  bool ephemeral_engine_cache = false;
  bool sqlite_secure_delete = true;
  bool block_service_workers = true;
  bool jit_default_disabled = false;
  bool webgl_default_disabled = false;
  std::string jit_allowlist;
  std::string webgl_allowlist;
  bool matrix_firewall_enabled = false;
  std::uint32_t matrix_block_mask = 0x9Bu; // PB_MATRIX_DEFAULT_MASK
  std::string matrix_allowlist;
  bool freeze_background_tabs = true;
  bool block_compression_dict = true;
  bool strip_auth_on_redirect = true;
  bool block_csp_reports = true;
  bool block_origin_trials = true;
  bool block_external_protocols = true;
  bool block_mixed_content = true;
  bool offline_mode = false;
  bool container_auto_purge = false;
  bool force_nosniff = true;
  bool webrtc_hard_disable = false;
  bool disable_ipv6 = false;
  bool block_dns_rebinding = true;
  bool block_storage_access_api = true;
  bool block_clipboard_read = true;
  bool strip_3p_etag = true;
  bool enforce_coop_same_origin = false;
  bool block_url_credentials = true;
  bool tls_min_1_3 = false;
  int cookie_max_days = 7;
  bool disable_shared_array_buffer = true;
  bool disable_wasm_simd_gc = false;
  bool disable_media_preload = true;
  bool block_mixed_forms = true;
  bool mask_os_window_title = true;
  int v8_max_heap_mb = 1024;
  bool disallow_cross_site_referrer_relax = true;
  bool disable_disk_code_cache = true;
  int storage_quota_cap_mb = 512;
  bool disable_media_capture_stream = true;
  bool disable_pointer_lock = true;
  bool block_back_hijack_beforeunload = true;
  bool force_allow_paste = true;
  bool force_context_menu = false;
  int remote_fonts_mode = 1;
  bool inject_upgrade_insecure_requests = true;
  bool inject_baseline_csp = true;
  bool strip_http_link_preload = true;
  bool disable_ws_deflate = true;
  bool strip_pac_url_path = true;
  bool spoof_navigator_online = true;
  bool disable_eme = true;
  bool disable_cookie_store = true;
  bool disable_cross_tab_sync = false;
  bool disable_fullscreen_api = false;
  bool disable_video_pip = true;
  int librejs_mode = 1;
  bool zoom_text_only = false;
  int reader_mode = 0; // 0=off, 1=dark, 2=light
  std::uint64_t fingerprint_seed = 0;
  std::string profile_key_file;
};

class live_backend {
public:
  live_backend() = default;
  live_backend(const live_backend &) = delete;
  live_backend &operator=(const live_backend &) = delete;
  ~live_backend() { shutdown(); }

  bool start(int argc, char **argv, bool software_rendering,
             std::string_view profile_dir = {}) {
    const std::string dir(profile_dir);
    return pb_engine_init(argc, argv, software_rendering ? 1 : 0,
                          dir.empty() ? nullptr : dir.c_str()) != 0;
  }

  [[nodiscard]] bool is_persistent() const noexcept {
    return pb_engine_is_persistent() != 0;
  }

  void shutdown() {
    for (auto &[id, handle] : fTabs) {
      if (handle)
        pb_engine_tab_destroy(handle);
    }
    fTabs.clear();
    pb_engine_shutdown();
  }

  void pump() { pb_engine_pump(); }

  [[nodiscard]] bool is_live() const noexcept { return pb_engine_is_live() != 0; }

  [[nodiscard]] std::string_view backend_name() const noexcept {
    const char *name = pb_engine_backend_name();
    return name ? std::string_view(name) : std::string_view("stub");
  }

  struct engine_caps {
    bool live_web = false;
    bool js_engine = false;
    bool jitless = false;
    bool extensions = false;
    bool tls = false;
    bool image_filter = false;
    bool containers = false;
    bool android_target = false;
    std::string engine_id;
    std::string js_engine_name;
    std::string tls_backend_name;
  };

  [[nodiscard]] engine_caps caps() const {
    pb_engine_caps raw{};
    pb_engine_get_caps(&raw);
    return engine_caps{
        .live_web = (raw.flags & PB_CAP_LIVE_WEB) != 0u,
        .js_engine = (raw.flags & PB_CAP_JS_ENGINE) != 0u,
        .jitless = (raw.flags & PB_CAP_JITLESS) != 0u,
        .extensions = (raw.flags & PB_CAP_EXTENSIONS) != 0u,
        .tls = (raw.flags & PB_CAP_TLS) != 0u,
        .image_filter = (raw.flags & PB_CAP_IMAGE_FILTER) != 0u,
        .containers = (raw.flags & PB_CAP_CONTAINERS) != 0u,
        .android_target = (raw.flags & PB_CAP_ANDROID_TARGET) != 0u,
        .engine_id = raw.engine_id[0] ? std::string(raw.engine_id) : std::string("stub"),
        .js_engine_name = raw.js_engine[0] ? std::string(raw.js_engine) : std::string("None"),
        .tls_backend_name = raw.tls_backend[0] ? std::string(raw.tls_backend) : std::string("None"),
    };
  }

  void apply_policy(const engine_policy &pol) {
    pb_engine_policy raw{};
    const auto copy_str = [](char *dst, std::size_t cap,
                             const std::string &src) {
      const std::size_t n = std::min(src.size(), cap - 1);
      if (n > 0)
        std::memcpy(dst, src.data(), n);
      dst[n] = '\0';
    };
    raw.tracking_protection = pol.tracking_protection;
    raw.block_tracking_content = pol.block_tracking_content ? 1 : 0;
    raw.https_only = pol.https_only ? 1 : 0;
    raw.send_dnt = pol.send_dnt ? 1 : 0;
    raw.send_gpc = pol.send_gpc ? 1 : 0;
    raw.trim_referer = pol.trim_referer;
    raw.block_third_party_cookies = pol.block_third_party_cookies ? 1 : 0;
    raw.block_hyperlink_auditing = pol.block_hyperlink_auditing ? 1 : 0;
    raw.javascript_enabled = pol.javascript_enabled ? 1 : 0;
    raw.webrtc_disable_non_proxied_udp =
        pol.webrtc_disable_non_proxied_udp ? 1 : 0;
    raw.block_popups = pol.block_popups ? 1 : 0;
    raw.downloads_always_ask = pol.downloads_always_ask ? 1 : 0;
    copy_str(raw.downloads_dir, sizeof(raw.downloads_dir), pol.downloads_dir);
    copy_str(raw.default_font_family, sizeof(raw.default_font_family),
             pol.default_font_family);
    raw.default_font_size = pol.default_font_size;
    copy_str(raw.font_serif, sizeof(raw.font_serif), pol.font_serif);
    copy_str(raw.font_sans, sizeof(raw.font_sans), pol.font_sans);
    copy_str(raw.font_monospace, sizeof(raw.font_monospace),
             pol.font_monospace);
    raw.font_monospace_size = pol.font_monospace_size;
    raw.font_min_size = pol.font_min_size;
    copy_str(raw.accept_languages, sizeof(raw.accept_languages),
             pol.accept_languages);
    raw.spellcheck_enabled = pol.spellcheck_enabled ? 1 : 0;
    raw.caret_browsing = pol.caret_browsing ? 1 : 0;
    raw.smooth_scroll = pol.smooth_scroll ? 1 : 0;
    raw.proxy_mode = pol.proxy_mode;
    copy_str(raw.proxy_server, sizeof(raw.proxy_server), pol.proxy_server);
    copy_str(raw.proxy_pac_url, sizeof(raw.proxy_pac_url), pol.proxy_pac_url);
    copy_str(raw.proxy_bypass_list, sizeof(raw.proxy_bypass_list),
             pol.proxy_bypass_list);
    raw.doh_mode = pol.doh_mode;
    copy_str(raw.doh_template, sizeof(raw.doh_template), pol.doh_template);
    raw.perm_geolocation = pol.perm_geolocation;
    raw.perm_camera = pol.perm_camera;
    raw.perm_microphone = pol.perm_microphone;
    raw.perm_notifications = pol.perm_notifications;
    raw.perm_autoplay = pol.perm_autoplay;
    raw.perm_clipboard = pol.perm_clipboard;
    raw.isolate_nss_certdb = pol.isolate_nss_certdb ? 1 : 0;
    raw.fp_resist_fingerprinting = pol.fp_resist_fingerprinting ? 1 : 0;
    raw.fp_canvas_noise = pol.fp_canvas_noise ? 1 : 0;
    raw.fp_webgl_mask = pol.fp_webgl_mask ? 1 : 0;
    raw.fp_audio_noise = pol.fp_audio_noise ? 1 : 0;
    raw.fp_cap_hardware = pol.fp_cap_hardware ? 1 : 0;
    raw.fp_spoof_timezone_utc = pol.fp_spoof_timezone_utc ? 1 : 0;
    raw.image_block_all = pol.image_block_all ? 1 : 0;
    raw.image_block_webp = pol.image_block_webp ? 1 : 0;
    raw.image_block_avif = pol.image_block_avif ? 1 : 0;
    raw.image_block_gif = pol.image_block_gif ? 1 : 0;
    raw.image_block_svg = pol.image_block_svg ? 1 : 0;
    raw.image_block_png = pol.image_block_png ? 1 : 0;
    raw.image_block_jpeg = pol.image_block_jpeg ? 1 : 0;
    raw.image_block_bmp_ico = pol.image_block_bmp_ico ? 1 : 0;
    raw.image_filter_strip_accept = pol.image_filter_strip_accept ? 1 : 0;
    copy_str(raw.image_blocked_extensions, sizeof(raw.image_blocked_extensions),
             pol.image_blocked_extensions);
    raw.block_local_network_access = pol.block_local_network_access ? 1 : 0;
    raw.block_speculation_prefetch = pol.block_speculation_prefetch ? 1 : 0;
    raw.harden_tls_hsts_altsvc = pol.harden_tls_hsts_altsvc ? 1 : 0;
    raw.proxy_fail_closed = pol.proxy_fail_closed ? 1 : 0;
    raw.strip_tracking_params = pol.strip_tracking_params ? 1 : 0;
    raw.block_bounce_tracking = pol.block_bounce_tracking ? 1 : 0;
    copy_str(raw.container_proxy_personal, sizeof(raw.container_proxy_personal),
             pol.container_proxy_personal);
    copy_str(raw.container_proxy_work, sizeof(raw.container_proxy_work),
             pol.container_proxy_work);
    copy_str(raw.container_proxy_banking, sizeof(raw.container_proxy_banking),
             pol.container_proxy_banking);
    copy_str(raw.container_proxy_shopping, sizeof(raw.container_proxy_shopping),
             pol.container_proxy_shopping);
    raw.ephemeral_engine_cache = pol.ephemeral_engine_cache ? 1 : 0;
    raw.sqlite_secure_delete = pol.sqlite_secure_delete ? 1 : 0;
    raw.block_service_workers = pol.block_service_workers ? 1 : 0;
    raw.jit_default_disabled = pol.jit_default_disabled ? 1 : 0;
    raw.webgl_default_disabled = pol.webgl_default_disabled ? 1 : 0;
    copy_str(raw.jit_allowlist, sizeof(raw.jit_allowlist), pol.jit_allowlist);
    copy_str(raw.webgl_allowlist, sizeof(raw.webgl_allowlist),
             pol.webgl_allowlist);
    raw.matrix_firewall_enabled = pol.matrix_firewall_enabled ? 1 : 0;
    raw.matrix_block_mask = pol.matrix_block_mask;
    copy_str(raw.matrix_allowlist, sizeof(raw.matrix_allowlist),
             pol.matrix_allowlist);
    raw.freeze_background_tabs = pol.freeze_background_tabs ? 1 : 0;
    raw.block_compression_dict = pol.block_compression_dict ? 1 : 0;
    raw.strip_auth_on_redirect = pol.strip_auth_on_redirect ? 1 : 0;
    raw.block_csp_reports = pol.block_csp_reports ? 1 : 0;
    raw.block_origin_trials = pol.block_origin_trials ? 1 : 0;
    raw.block_external_protocols = pol.block_external_protocols ? 1 : 0;
    raw.block_mixed_content = pol.block_mixed_content ? 1 : 0;
    raw.offline_mode = pol.offline_mode ? 1 : 0;
    raw.container_auto_purge = pol.container_auto_purge ? 1 : 0;
    raw.force_nosniff = pol.force_nosniff ? 1 : 0;
    raw.webrtc_hard_disable = pol.webrtc_hard_disable ? 1 : 0;
    raw.disable_ipv6 = pol.disable_ipv6 ? 1 : 0;
    raw.block_dns_rebinding = pol.block_dns_rebinding ? 1 : 0;
    raw.block_storage_access_api = pol.block_storage_access_api ? 1 : 0;
    raw.block_clipboard_read = pol.block_clipboard_read ? 1 : 0;
    raw.strip_3p_etag = pol.strip_3p_etag ? 1 : 0;
    raw.enforce_coop_same_origin = pol.enforce_coop_same_origin ? 1 : 0;
    raw.block_url_credentials = pol.block_url_credentials ? 1 : 0;
    raw.tls_min_1_3 = pol.tls_min_1_3 ? 1 : 0;
    raw.cookie_max_days = pol.cookie_max_days;
    raw.disable_shared_array_buffer = pol.disable_shared_array_buffer ? 1 : 0;
    raw.disable_wasm_simd_gc = pol.disable_wasm_simd_gc ? 1 : 0;
    raw.disable_media_preload = pol.disable_media_preload ? 1 : 0;
    raw.block_mixed_forms = pol.block_mixed_forms ? 1 : 0;
    raw.mask_os_window_title = pol.mask_os_window_title ? 1 : 0;
    raw.v8_max_heap_mb = pol.v8_max_heap_mb;
    raw.disallow_cross_site_referrer_relax =
        pol.disallow_cross_site_referrer_relax ? 1 : 0;
    raw.disable_disk_code_cache = pol.disable_disk_code_cache ? 1 : 0;
    raw.storage_quota_cap_mb = pol.storage_quota_cap_mb;
    raw.disable_media_capture_stream = pol.disable_media_capture_stream ? 1 : 0;
    raw.disable_pointer_lock = pol.disable_pointer_lock ? 1 : 0;
    raw.block_back_hijack_beforeunload =
        pol.block_back_hijack_beforeunload ? 1 : 0;
    raw.force_allow_paste = pol.force_allow_paste ? 1 : 0;
    raw.force_context_menu = pol.force_context_menu ? 1 : 0;
    raw.remote_fonts_mode = pol.remote_fonts_mode;
    raw.inject_upgrade_insecure_requests =
        pol.inject_upgrade_insecure_requests ? 1 : 0;
    raw.inject_baseline_csp = pol.inject_baseline_csp ? 1 : 0;
    raw.strip_http_link_preload = pol.strip_http_link_preload ? 1 : 0;
    raw.disable_ws_deflate = pol.disable_ws_deflate ? 1 : 0;
    raw.strip_pac_url_path = pol.strip_pac_url_path ? 1 : 0;
    raw.spoof_navigator_online = pol.spoof_navigator_online ? 1 : 0;
    raw.disable_eme = pol.disable_eme ? 1 : 0;
    raw.disable_cookie_store = pol.disable_cookie_store ? 1 : 0;
    raw.disable_cross_tab_sync = pol.disable_cross_tab_sync ? 1 : 0;
    raw.disable_fullscreen_api = pol.disable_fullscreen_api ? 1 : 0;
    raw.disable_video_pip = pol.disable_video_pip ? 1 : 0;
    raw.librejs_mode = pol.librejs_mode;
    raw.zoom_text_only = pol.zoom_text_only ? 1 : 0;
    raw.reader_mode = pol.reader_mode;
    raw.fingerprint_seed = pol.fingerprint_seed;
    copy_str(raw.profile_key_file, sizeof(raw.profile_key_file),
             pol.profile_key_file);
    pb_engine_apply_policy(&raw);
  }

  void clear_cookies(std::string_view container = "all") {
    const std::string c(container);
    pb_engine_clear_cookies(c.empty() ? nullptr : c.c_str());
  }

  void clear_cache() { pb_engine_clear_cache(); }

  void rotate_fingerprint_seed() { pb_engine_rotate_fingerprint_seed(); }

  int reload_filters(std::string_view filters_dir) {
    const std::string d(filters_dir);
    return pb_engine_reload_filters(d.empty() ? nullptr : d.c_str());
  }

  [[nodiscard]] int filter_rule_count() const {
    return pb_engine_filter_rule_count();
  }

  [[nodiscard]] std::vector<audit_log_entry>
  poll_audit_log(int max_count = 12) const {
    std::array<pb_engine_audit_entry, 16> buf{};
    const int req = std::clamp(max_count, 1, static_cast<int>(buf.size()));
    const int n = pb_engine_get_audit_log(buf.data(), req);
    std::vector<audit_log_entry> out;
    out.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
      out.push_back(audit_log_entry{
          .seq = buf[static_cast<std::size_t>(i)].seq,
          .reason = buf[static_cast<std::size_t>(i)].reason,
          .host = buf[static_cast<std::size_t>(i)].host,
      });
    }
    return out;
  }

  void clear_audit_log() { pb_engine_clear_audit_log(); }

  [[nodiscard]] std::vector<download_snapshot> poll_downloads() const {
    std::array<pb_engine_download_info, 16> buf{};
    const int n =
        pb_engine_poll_downloads(buf.data(), static_cast<int>(buf.size()));
    std::vector<download_snapshot> out;
    out.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
      out.push_back(download_snapshot{
          .id = buf[static_cast<std::size_t>(i)].id,
          .percent = buf[static_cast<std::size_t>(i)].percent,
          .in_progress = buf[static_cast<std::size_t>(i)].in_progress != 0,
          .complete = buf[static_cast<std::size_t>(i)].complete != 0,
          .canceled = buf[static_cast<std::size_t>(i)].canceled != 0,
          .received_bytes = buf[static_cast<std::size_t>(i)].received_bytes,
          .total_bytes = buf[static_cast<std::size_t>(i)].total_bytes,
          .filename = buf[static_cast<std::size_t>(i)].filename,
          .full_path = buf[static_cast<std::size_t>(i)].full_path,
          .url = buf[static_cast<std::size_t>(i)].url,
      });
    }
    return out;
  }

  void ensure_tab(tab_id id, std::string_view url, int width, int height,
                  tab_container container = tab_container::none) {
    if (!is_live())
      return;
    if (fTabs.contains(id.value))
      return;
    const std::string target(url);
    const std::string ckey(container_key(container));
    pb_engine_tab *handle =
        pb_engine_tab_create(target.c_str(), width, height, ckey.c_str());
    if (handle) {
      pb_engine_tab_set_app_id(handle, id.value);
      fTabs.emplace(id.value, handle);
    }
  }

  void close_tab(tab_id id) {
    const auto it = fTabs.find(id.value);
    if (it == fTabs.end())
      return;
    if (it->second)
      pb_engine_tab_destroy(it->second);
    fTabs.erase(it);
  }

  void resize(tab_id id, int width, int height) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_resize(h, width, height);
  }

  void set_background(tab_id id, bool hidden, bool freeze) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_set_background(h, hidden ? 1 : 0, freeze ? 1 : 0);
  }

  void navigate(tab_id id, std::string_view url, int width = 1280,
                int height = 680,
                tab_container container = tab_container::none) {
    if (!is_live())
      return;
    if (pb_engine_tab *h = find(id)) {
      const std::string target(url);
      pb_engine_tab_load_url(h, target.c_str());
    } else {
      ensure_tab(id, url, width, height, container);
    }
  }

  void go_back(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_go_back(h);
  }

  void go_forward(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_go_forward(h);
  }

  void reload(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_reload(h);
  }

  void stop_load(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_stop_load(h);
  }

  void copy(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_copy(h);
  }

  void paste(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_paste(h);
  }

  void select_all(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_select_all(h);
  }

  void set_zoom(tab_id id, int zoom_percent) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_set_zoom(h, zoom_percent);
  }

  void find(tab_id id, std::string_view query, bool forward, bool match_case,
            bool find_next) {
    if (pb_engine_tab *h = find(id)) {
      const std::string q(query);
      pb_engine_tab_find(h, q.c_str(), forward ? 1 : 0, match_case ? 1 : 0,
                         find_next ? 1 : 0);
    }
  }

  void stop_find(tab_id id) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_stop_find(h);
  }

  void mouse_move(tab_id id, int x, int y, bool leave) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_mouse_move(h, x, y, leave ? 1 : 0);
  }

  void mouse_button(tab_id id, int x, int y, int button, bool mouse_up,
                    int click_count = 1) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_mouse_button(h, x, y, button, mouse_up ? 1 : 0,
                                 click_count);
  }

  void mouse_wheel(tab_id id, int x, int y, int dx, int dy) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_mouse_wheel(h, x, y, dx, dy);
  }

  void key(tab_id id, int windows_vk, std::uint32_t mods, bool down) {
    if (pb_engine_tab *h = find(id))
      pb_engine_tab_key(h, windows_vk, mods, down ? 1 : 0);
  }

  void text_commit(tab_id id, std::string_view utf8) {
    pb_engine_tab *h = find(id);
    if (!h)
      return;
    // Decode UTF-8 into Unicode scalar values for CEF KEYEVENT_CHAR.
    std::size_t i = 0;
    while (i < utf8.size()) {
      const auto b0 = static_cast<unsigned char>(utf8[i]);
      std::uint32_t cp = 0;
      if (b0 < 0x80u) {
        cp = b0;
        ++i;
      } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
        cp = ((b0 & 0x1Fu) << 6) |
             (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
        i += 2;
      } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
        cp = ((b0 & 0x0Fu) << 12) |
             ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
        i += 3;
      } else {
        ++i;
        continue;
      }
      pb_engine_tab_char(h, cp);
    }
  }

  [[nodiscard]] std::optional<tab_snapshot> poll(tab_id id) const {
    pb_engine_tab *h = find(id);
    if (!h)
      return std::nullopt;
    pb_engine_tab_state raw{};
    if (!pb_engine_tab_poll(h, &raw))
      return std::nullopt;
    tab_snapshot out{};
    out.frame_rev = raw.frame_rev;
    out.width = raw.width;
    out.height = raw.height;
    out.loading = raw.loading != 0;
    out.can_go_back = raw.can_go_back != 0;
    out.can_go_forward = raw.can_go_forward != 0;
    out.find_count = raw.find_count;
    out.find_active = raw.find_active;
    out.cursor_type = raw.cursor_type;
    out.blocked_trackers = raw.blocked_trackers;
    out.blocked_images = raw.blocked_images;
    out.blocked_popups = raw.blocked_popups;
    out.https_upgrades = raw.https_upgrades;
    out.blocked_local_requests = raw.blocked_local_requests;
    out.stripped_tracking_params = raw.stripped_tracking_params;
    out.librejs_free_scripts = raw.librejs_free_scripts;
    out.librejs_blocked_scripts = raw.librejs_blocked_scripts;
    out.favicon_rev = raw.favicon_rev;
    out.favicon_w = raw.favicon_w;
    out.favicon_h = raw.favicon_h;
    out.context_menu_rev = raw.context_menu_rev;
    out.ctx_x = raw.ctx_x;
    out.ctx_y = raw.ctx_y;
    out.ctx_is_editable = raw.ctx_is_editable != 0;
    out.ctx_has_selection = raw.ctx_has_selection != 0;
    out.popup_rev = raw.popup_rev;
    out.title = raw.title;
    out.url = raw.url;
    out.status = raw.status;
    out.ctx_link_url = raw.ctx_link_url;
    out.ctx_selection = raw.ctx_selection;
    out.popup_url = raw.popup_url;
    out.tls_version = raw.tls_version;
    out.tls_cipher = raw.tls_cipher;
    out.tls_subject = raw.tls_subject;
    out.tls_issuer = raw.tls_issuer;
    out.tls_fingerprint = raw.tls_fingerprint;
    return out;
  }

  [[nodiscard]] bool copy_favicon_if_newer(tab_id id, std::uint64_t &io_rev,
                                           std::vector<std::uint8_t> &rgba,
                                           int &out_w, int &out_h) const {
    pb_engine_tab *h = find(id);
    if (!h)
      return false;
    pb_engine_tab_state raw{};
    if (!pb_engine_tab_poll(h, &raw) || raw.favicon_rev == 0 ||
        raw.favicon_rev == io_rev || raw.favicon_w <= 0 || raw.favicon_h <= 0)
      return false;
    const std::size_t need = static_cast<std::size_t>(raw.favicon_w) *
                             static_cast<std::size_t>(raw.favicon_h) * 4u;
    if (rgba.size() < need)
      rgba.resize(need);
    std::uint64_t got_rev = 0;
    if (!pb_engine_tab_copy_favicon_rgba(h, rgba.data(), rgba.size(), &out_w,
                                         &out_h, &got_rev))
      return false;
    io_rev = got_rev;
    return true;
  }

  [[nodiscard]] bool copy_frame_if_newer(tab_id id, std::uint64_t &io_rev,
                                         std::vector<std::uint8_t> &rgba,
                                         int &out_w, int &out_h) const {
    pb_engine_tab *h = find(id);
    if (!h)
      return false;
    pb_engine_tab_state raw{};
    if (!pb_engine_tab_poll(h, &raw) || raw.frame_rev == 0 ||
        raw.frame_rev == io_rev || raw.width <= 0 || raw.height <= 0)
      return false;
    const std::size_t need =
        static_cast<std::size_t>(raw.width) * static_cast<std::size_t>(raw.height) * 4u;
    if (rgba.size() < need)
      rgba.resize(need);
    std::uint64_t got_rev = 0;
    if (!pb_engine_tab_copy_rgba(h, rgba.data(), rgba.size(), &out_w, &out_h,
                                 &got_rev))
      return false;
    io_rev = got_rev;
    return true;
  }

  // ---- Firefox WebExtension Runtime (PB-GeckoExt) --------------------------
  bool install_extension(std::string_view source_path, std::string &out_uuid,
                         std::string &out_err) {
    const std::string p(source_path);
    char ubuf[64] = "";
    char ebuf[256] = "";
    const bool ok =
        pb_engine_ext_install(p.c_str(), ubuf, sizeof(ubuf), ebuf,
                              sizeof(ebuf)) != 0;
    out_uuid = ubuf;
    out_err = ebuf;
    return ok;
  }

  bool set_extension_enabled(std::string_view uuid, bool enabled) {
    const std::string u(uuid);
    return pb_engine_ext_set_enabled(u.c_str(), enabled ? 1 : 0) != 0;
  }

  bool remove_extension(std::string_view uuid) {
    const std::string u(uuid);
    return pb_engine_ext_remove(u.c_str()) != 0;
  }

  [[nodiscard]] std::vector<extension_entry> poll_extensions() const {
    std::array<pb_engine_ext_info, 32> buf{};
    const int n =
        pb_engine_ext_list(buf.data(), static_cast<int>(buf.size()));
    std::vector<extension_entry> out;
    out.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
      const auto &s = buf[static_cast<std::size_t>(i)];
      out.push_back(extension_entry{
          .uuid = s.uuid,
          .gecko_id = s.gecko_id,
          .name = s.name,
          .version = s.version,
          .description = s.description,
          .action_title = s.action_title,
          .popup_url = s.popup_url,
          .options_url = s.options_url,
          .badge_text = s.badge_text,
          .badge_color = s.badge_color[0] ? s.badge_color : "#4A6CF7",
          .manifest_version = s.manifest_version,
          .enabled = s.enabled != 0,
          .bg_running = s.bg_running != 0,
          .content_script_count = s.content_script_count,
          .webrequest_hook_count = s.webrequest_hook_count,
          .dnr_rule_count = s.dnr_rule_count,
          .blocked_count = s.blocked_count,
          .menu_count = s.menu_count,
          .dynamic_cs_count = s.dynamic_cs_count,
          .filter_count = s.filter_count,
          .icon_w = s.icon_w,
          .icon_h = s.icon_h,
          .icon_rev = s.icon_rev,
      });
    }
    return out;
  }

  [[nodiscard]] bool copy_extension_icon_if_newer(
      std::string_view uuid, std::uint64_t target_rev, int expect_w,
      int expect_h, std::uint64_t &io_rev, std::vector<std::uint8_t> &rgba,
      int &out_w, int &out_h) const {
    if (target_rev == 0 || target_rev == io_rev || expect_w <= 0 ||
        expect_h <= 0)
      return false;
    const std::size_t need =
        static_cast<std::size_t>(expect_w) * static_cast<std::size_t>(expect_h) * 4u;
    if (rgba.size() < need)
      rgba.resize(need);
    const std::string u(uuid);
    std::uint64_t got_rev = 0;
    if (!pb_engine_ext_copy_icon_rgba(u.c_str(), rgba.data(), rgba.size(),
                                      &out_w, &out_h, &got_rev))
      return false;
    io_rev = got_rev;
    return true;
  }

  [[nodiscard]] std::vector<extension_menu_entry> poll_extension_menus() const {
    std::array<pb_engine_ext_menu_item, 32> buf{};
    const int n =
        pb_engine_ext_list_menus(buf.data(), static_cast<int>(buf.size()));
    std::vector<extension_menu_entry> out;
    out.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
      const auto &s = buf[static_cast<std::size_t>(i)];
      out.push_back(extension_menu_entry{
          .ext_uuid = s.ext_uuid,
          .ext_name = s.ext_name,
          .menu_id = s.menu_id,
          .title = s.title,
          .contexts = s.contexts,
      });
    }
    return out;
  }

  void click_extension_menu(std::string_view uuid, std::string_view menu_id,
                            tab_id active_id, std::string_view page_url,
                            std::string_view link_url,
                            std::string_view selection) {
    const std::string u(uuid), mid(menu_id), pu(page_url), lu(link_url),
        sel(selection);
    pb_engine_ext_click_menu(u.c_str(), mid.c_str(), active_id.value,
                             pu.c_str(), lu.c_str(), sel.c_str());
  }

  void sync_extension_tabs(std::string_view tabs_json) {
    const std::string j(tabs_json);
    pb_engine_ext_sync_tabs(j.c_str());
  }

  void sync_extension_bookmarks(std::string_view bookmarks_json) {
    const std::string j(bookmarks_json);
    pb_engine_ext_sync_bookmarks(j.c_str());
  }

  void sync_extension_history(std::string_view history_json) {
    const std::string j(history_json);
    pb_engine_ext_sync_history(j.c_str());
  }

  [[nodiscard]] std::optional<std::string> poll_extension_action() {
    char buf[4096] = "";
    if (pb_engine_ext_poll_action(buf, sizeof(buf)) != 0 && buf[0] != '\0')
      return std::string(buf);
    return std::nullopt;
  }

  void trigger_extension_action(std::string_view uuid, tab_id active_id) {
    const std::string u(uuid);
    pb_engine_ext_trigger_action(u.c_str(), active_id.value);
  }

  bool open_extension_popup(std::string_view uuid, int width, int height) {
    const std::string u(uuid);
    return pb_engine_ext_popup_open(u.c_str(), width, height) != 0;
  }

  void close_extension_popup() { pb_engine_ext_popup_close(); }

  [[nodiscard]] bool copy_extension_popup_if_newer(
      std::uint64_t &io_rev, std::vector<std::uint8_t> &rgba, int &out_w,
      int &out_h) const {
    int pw = 0, ph = 0;
    std::uint64_t prev = 0;
    if (!pb_engine_ext_popup_poll(&pw, &ph, &prev) || prev == 0 ||
        prev == io_rev || pw <= 0 || ph <= 0)
      return false;
    const std::size_t need =
        static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph) * 4u;
    if (rgba.size() < need)
      rgba.resize(need);
    std::uint64_t got_rev = 0;
    if (!pb_engine_ext_popup_copy_rgba(rgba.data(), rgba.size(), &out_w, &out_h,
                                       &got_rev))
      return false;
    io_rev = got_rev;
    return true;
  }

  void popup_mouse_move(int x, int y, bool leave) {
    pb_engine_ext_popup_mouse_move(x, y, leave ? 1 : 0);
  }
  void popup_mouse_button(int x, int y, int button, bool mouse_up,
                          int click_count = 1) {
    pb_engine_ext_popup_mouse_button(x, y, button, mouse_up ? 1 : 0,
                                     click_count);
  }
  void popup_mouse_wheel(int x, int y, int dx, int dy) {
    pb_engine_ext_popup_mouse_wheel(x, y, dx, dy);
  }
  void popup_key(int windows_vk, std::uint32_t mods, bool down) {
    pb_engine_ext_popup_key(windows_vk, mods, down ? 1 : 0);
  }
  void popup_text_commit(std::string_view utf8) {
    std::size_t i = 0;
    while (i < utf8.size()) {
      const auto b0 = static_cast<unsigned char>(utf8[i]);
      std::uint32_t cp = 0;
      if (b0 < 0x80u) {
        cp = b0;
        ++i;
      } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
        cp = ((b0 & 0x1Fu) << 6) |
             (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
        i += 2;
      } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
        cp = ((b0 & 0x0Fu) << 12) |
             ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
        i += 3;
      } else {
        ++i;
        continue;
      }
      pb_engine_ext_popup_char(cp);
    }
  }

private:
  [[nodiscard]] pb_engine_tab *find(tab_id id) const noexcept {
    const auto it = fTabs.find(id.value);
    return it == fTabs.end() ? nullptr : it->second;
  }

  std::unordered_map<std::uint64_t, pb_engine_tab *> fTabs;
};

} // namespace pb::engine
