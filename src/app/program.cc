// SPDX-License-Identifier: AGPL-3.0-only
// pb.app.program: owns browser state, profile persistence (pb.storage), typed
// UI request processing, and live Chromium/CEF engine synchronization.
module;
#include "engine/pb_net_guard.h"
#include "platform/window_actions.h"

export module pb.app.program;

import std;
import splice;
import skiff.scene;
import pb.core;
import pb.requests;
import pb.storage;
import pb.engine;
import pb.ui;

export namespace pb::app {

using window_scene = skiff::scene::Scene<ui::browser_window>;

struct launch_options {
  int argc = 0;
  char **argv = nullptr;
  std::optional<ui_era> era;
  std::optional<color_scheme> scheme;
  std::optional<ui_density> density;
  std::optional<bool> vertical_tabs;
  std::optional<bool> sidebar_expanded;
  int width = 1280;
  int height = 800;
  bool force_software = false;
  bool force_gpu = false;
  bool ephemeral = false;
  std::string profile_dir;
  bool open_menu = false;
  bool open_identity = false;
  bool open_downloads = false;
  bool open_find = false;
  bool open_sidebar = false;
  bool open_urlbar = false;
  bool open_tab_menu = false;
  bool pin_first = false;
  int preview_tab_index = 0;
  sidebar_panel sidebar_panel_init = sidebar_panel::none;
  std::string prefs_section;
  prefs_dialog prefs_dialog_init = prefs_dialog::none;
  std::string initial_url;
  std::vector<std::string> install_extensions;
};

struct program {
  browser_state state;
  requests queue;
  engine::live_backend engine;
  window_scene scene{std::in_place};
  skiff::scene::detail::PlainPaint paint;
  float initial_width = 1280.0f;
  float initial_height = 800.0f;
  bool dirty = false;
  std::chrono::steady_clock::time_point dirty_since{};
  std::string last_window_title;
  std::string last_ext_tabs_json;
  std::string last_ext_bookmarks_json;
  std::string last_ext_history_json;

  explicit program(const launch_options &opts)
      : state(initial_state()),
        initial_width(static_cast<float>(opts.width)),
        initial_height(static_cast<float>(opts.height)) {
    state.vault_self_test_ok = storage::vault::self_test();
    state.ephemeral_mode = opts.ephemeral;
    bool loaded_profile = false;
    if (!state.ephemeral_mode) {
      state.profile_dir = opts.profile_dir.empty()
                              ? storage::default_profile_dir()
                              : opts.profile_dir;
      loaded_profile = storage::load_profile(state.profile_dir, state);
      state.last_saved_status =
          loaded_profile ? "Loaded from profile" : "New profile";
      state.vault_present = storage::vault::exists(state.profile_dir);
      state.prefs.primary_password_enabled = state.vault_present;
    } else {
      state.profile_dir.clear();
      state.last_saved_status = "Ephemeral (RAM-only)";
      state.vault_present = false;
      state.prefs.primary_password_enabled = false;
    }
    refresh_nss_path();

    // Explicit CLI overrides take precedence over persisted preferences.
    if (opts.era)
      state.era = *opts.era;
    if (opts.scheme)
      state.scheme = *opts.scheme;
    if (opts.density)
      state.density = *opts.density;
    if (opts.vertical_tabs) {
      state.vertical_tabs = *opts.vertical_tabs;
      if (state.vertical_tabs)
        state.sidebar_open = true;
    }
    if (opts.sidebar_expanded)
      state.sidebar_expanded = *opts.sidebar_expanded;
    if (!opts.prefs_section.empty())
      state.prefs_section = opts.prefs_section;
    if (opts.prefs_dialog_init != prefs_dialog::none)
      seed_dialog_draft(opts.prefs_dialog_init, false);

    state.app_menu_open = opts.open_menu;
    state.identity_popup_open = opts.open_identity;
    state.downloads_popup_open = opts.open_downloads;
    state.find.open = opts.open_find;
    if (opts.open_sidebar || opts.sidebar_panel_init != sidebar_panel::none)
      state.sidebar_open = true;
    if (opts.sidebar_panel_init != sidebar_panel::none)
      state.active_sidebar_panel = opts.sidebar_panel_init;
    else if (opts.open_sidebar && !state.vertical_tabs &&
             state.active_sidebar_panel == sidebar_panel::none)
      state.active_sidebar_panel = sidebar_panel::bookmarks;

    state.urlbar_open = opts.open_urlbar;
    if (opts.pin_first && !state.tabs.empty())
      state.tabs.front().pinned = true;
    if (opts.preview_tab_index >= 1 &&
        static_cast<std::size_t>(opts.preview_tab_index) <= state.tabs.size()) {
      state.forced_preview_tab =
          state.tabs[static_cast<std::size_t>(opts.preview_tab_index - 1)].id;
    }
    if (opts.open_tab_menu && !state.tabs.empty()) {
      state.context_menu = context_menu_state{
          .kind = context_menu_kind::tab,
          .x = 240.0f,
          .y = 42.0f,
          .target_tab = state.tabs.front().id,
      };
    }
    if (!opts.initial_url.empty()) {
      if (tab *active = state.current_tab()) {
        active->url = opts.initial_url;
        active->title = is_internal_page(opts.initial_url)
                            ? std::string(internal_page_title(opts.initial_url))
                            : opts.initial_url;
        active->history = {opts.initial_url};
        active->history_index = 0;
        active->secure = opts.initial_url.starts_with("https://") ||
                         opts.initial_url.starts_with("about:");
        state.status_text = is_internal_page(opts.initial_url)
                                ? std::string{}
                                : opts.initial_url;
      }
    }

    const std::string engine_profile =
        (!state.ephemeral_mode && !state.prefs.ephemeral_engine_cache)
            ? state.profile_dir
            : std::string{};
    // Block 4 (#16/#17): when ephemeral engine mode is enabled on a persistent
    // profile, securely zero-wipe any leftover plaintext Chromium engine cache
    // / SQLite / LevelDB / GPUCache directory on disk before launch.
    if (!state.ephemeral_mode && state.prefs.ephemeral_engine_cache &&
        !state.profile_dir.empty()) {
      storage::secure_wipe_tree(std::filesystem::path(state.profile_dir) /
                                "engine");
      storage::secure_wipe_tree(std::filesystem::path(state.profile_dir) /
                                "content");
    } else if (!state.ephemeral_mode && state.prefs.disable_disk_code_cache &&
               !state.profile_dir.empty()) {
      // Critique #74: securely wipe any leftover plaintext V8 JS/WASM Code Cache
      // or GPU shader disk cache artifacts even on persistent profiles.
      for (const char *root_sub : {"engine", "content"}) {
        const auto eng = std::filesystem::path(state.profile_dir) / root_sub;
        storage::secure_wipe_tree(eng / "Code Cache");
        storage::secure_wipe_tree(eng / "Default" / "Code Cache");
        storage::secure_wipe_tree(eng / "GPUCache");
        storage::secure_wipe_tree(eng / "Default" / "GPUCache");
        storage::secure_wipe_tree(eng / "GrShaderCache");
      }
    }
    // Pre-apply policy before engine.start() so pb_engine_init() and subprocess
    // command-line switches see isolate_nss_certdb, TZ=UTC, and fp_* flags.
    sync_engine_policy();
    engine.start(opts.argc, opts.argv,
                 opts.force_software || !state.prefs.hardware_acceleration,
                 engine_profile);
    state.engine_persistent = engine.is_persistent();
    const auto ec = engine.caps();
    state.engine_has_js = ec.js_engine;
    state.engine_jitless = ec.jitless;
    state.engine_has_extensions = ec.extensions;
    state.engine_has_tls = ec.tls;
    state.is_android = ec.android_target;
    state.engine_id = ec.engine_id;
    state.js_engine_name = ec.js_engine_name;
    state.tls_backend_name = ec.tls_backend_name;
    if (!state.engine_has_js)
      state.prefs.javascript_enabled = false;
    if (state.is_android) {
      pb_platform_install_mobile_hooks();
      if (const char *dl = std::getenv("PB_ANDROID_DOWNLOADS_DIR");
          dl && dl[0] != '\0' && state.prefs.downloads_dir == "~/Downloads") {
        state.prefs.downloads_dir = dl;
      }
      if (!loaded_profile) {
        if (!opts.density)
          state.density = ui_density::touch;
        state.show_bookmarks_bar = false;
        if (!state.engine_has_js) {
          state.prefs.default_zoom_percent = 125;
          for (tab &t : state.tabs)
            t.zoom_percent = 125;
        }
      }
      if (opts.initial_url.empty()) {
        if (const char *lurl = std::getenv("PB_ANDROID_LAUNCH_URL");
            lurl && lurl[0] != '\0') {
          navigate_active(lurl);
        }
      }
    }
    sync_engine_policy();
    state.loaded_filter_rules = engine.filter_rule_count();
    if (state.engine_has_extensions) {
      for (const auto &ext_path : opts.install_extensions) {
        std::string uuid, err;
        if (engine.install_extension(ext_path, uuid, err)) {
          state.ext_status_msg = "Installed Firefox add-on (" + uuid + ")";
        } else if (!err.empty()) {
          state.ext_status_msg = "Install failed: " + err;
        }
      }
      state.extensions = engine.poll_extensions();
      sync_extension_tabs_json();
    } else if (!opts.install_extensions.empty()) {
      state.ext_status_msg =
          "Extensions disabled in this modular build (no JS engine).";
    }

    if (const tab *active = state.current_tab();
        active && !is_internal_page(active->url)) {
      engine.ensure_tab(active->id, active->url, opts.width,
                        std::max(200, opts.height - 113), active->container);
      if (active->zoom_percent != 100)
        engine.set_zoom(active->id, active->zoom_percent);
    }

    // Persist initial/overridden profile promptly so crashes or SIGTERM still
    // retain user state on disk.
    if (!state.ephemeral_mode)
      flush_profile();
  }

  [[nodiscard]] window_scene &window() noexcept { return scene; }
  [[nodiscard]] skiff::scene::detail::PlainPaint &painting() noexcept {
    return paint;
  }

  void mark_dirty() {
    if (state.ephemeral_mode)
      return;
    if (!dirty) {
      dirty = true;
      dirty_since = std::chrono::steady_clock::now();
    }
  }

  void flush_profile() {
    if (state.ephemeral_mode || state.profile_dir.empty())
      return;
    if (storage::save_profile(state.profile_dir, state)) {
      dirty = false;
      state.last_saved_status = "Saved";
    } else {
      state.last_saved_status = "Save failed";
    }
  }

  void seed_dialog_draft(prefs_dialog d, bool preset_history = false) {
    state.active_prefs_dialog = d;
    ++state.prefs_dialog_rev;
    if (d == prefs_dialog::connection) {
      state.draft_proxy_mode = state.prefs.proxy_mode;
      state.draft_proxy_https_sharing = state.prefs.proxy_https_sharing;
      state.draft_proxy_socks_version = state.prefs.proxy_socks_version;
      state.draft_proxy_autologin = state.prefs.proxy_autologin;
      state.draft_proxy_socks_remote_dns = state.prefs.proxy_socks_remote_dns;
    } else if (d == prefs_dialog::languages) {
      state.draft_accept_languages = state.prefs.accept_languages;
    } else if (d == prefs_dialog::clear_data) {
      state.clear_data_cookies = !preset_history;
      state.clear_data_cache = !preset_history;
      state.clear_data_history = preset_history;
    } else if (d == prefs_dialog::perm_location) {
      state.draft_perm_value = state.prefs.perm_geolocation;
    } else if (d == prefs_dialog::perm_camera) {
      state.draft_perm_value = state.prefs.perm_camera;
    } else if (d == prefs_dialog::perm_microphone) {
      state.draft_perm_value = state.prefs.perm_microphone;
    } else if (d == prefs_dialog::perm_notifications) {
      state.draft_perm_value = state.prefs.perm_notifications;
    } else if (d == prefs_dialog::perm_autoplay) {
      state.draft_perm_value = state.prefs.perm_autoplay;
    } else if (d == prefs_dialog::perm_clipboard) {
      state.draft_perm_value = state.prefs.perm_clipboard;
    } else if (d == prefs_dialog::perm_images) {
      state.draft_image_block_all = state.prefs.image_block_all;
      state.draft_image_block_webp = state.prefs.image_block_webp;
      state.draft_image_block_avif = state.prefs.image_block_avif;
      state.draft_image_block_gif = state.prefs.image_block_gif;
      state.draft_image_block_svg = state.prefs.image_block_svg;
      state.draft_image_block_png = state.prefs.image_block_png;
      state.draft_image_block_jpeg = state.prefs.image_block_jpeg;
      state.draft_image_block_bmp_ico = state.prefs.image_block_bmp_ico;
      state.draft_image_filter_strip_accept =
          state.prefs.image_filter_strip_accept;
    } else if (d == prefs_dialog::primary_password) {
      state.vault_status_msg.clear();
    }
  }

  void refresh_nss_path() {
    if (!state.prefs.isolate_nss_certdb) {
      state.nss_db_path = "Host shared (~/.pki/nssdb)";
    } else if (state.ephemeral_mode || state.profile_dir.empty()) {
      state.nss_db_path = "In-memory only (NSS_NoDB_Init)";
    } else {
      state.nss_db_path = state.profile_dir + "/nssdb";
    }
  }

  void sync_engine_policy() {
    std::string key_file;
    if (!state.ephemeral_mode && state.vault_unlocked &&
        state.vault_profile_key_hex.size() == 64) {
      key_file = storage::vault::export_engine_key_file(
          state.profile_dir, state.vault_profile_key_hex);
    }
    engine::engine_policy pol{
        .tracking_protection = state.prefs.tracking_protection,
        .block_tracking_content = state.prefs.block_tracking_content,
        .https_only = state.prefs.https_only,
        .send_dnt = state.prefs.send_dnt,
        .send_gpc = state.prefs.send_gpc,
        .trim_referer = state.prefs.trim_referer,
        .block_third_party_cookies = state.prefs.block_third_party_cookies,
        .block_hyperlink_auditing = state.prefs.block_hyperlink_auditing,
        .javascript_enabled = state.prefs.javascript_enabled,
        .webrtc_disable_non_proxied_udp =
            state.prefs.webrtc_disable_non_proxied_udp,
        .block_popups = state.prefs.block_popups,
        .downloads_always_ask = state.prefs.downloads_always_ask,
        .downloads_dir = state.prefs.downloads_dir,
        .default_font_family = state.prefs.default_font_family,
        .default_font_size = state.prefs.default_font_size,
        .font_serif = state.prefs.font_serif,
        .font_sans = state.prefs.font_sans,
        .font_monospace = state.prefs.font_monospace,
        .font_monospace_size = state.prefs.font_monospace_size,
        .font_min_size = state.prefs.font_min_size,
        .accept_languages = state.prefs.accept_languages,
        .spellcheck_enabled = state.prefs.spellcheck_enabled,
        .caret_browsing = state.prefs.caret_browsing,
        .smooth_scroll = state.prefs.browsing_smooth_scroll,
        .proxy_mode = state.prefs.proxy_mode,
        .proxy_server = build_chromium_proxy_rules(state.prefs),
        .proxy_pac_url = state.prefs.proxy_pac_url,
        .proxy_bypass_list = state.prefs.proxy_bypass_list,
        .doh_mode = state.prefs.doh_mode,
        .doh_template =
            std::string(doh_provider_template(state.prefs.doh_provider)),
        .perm_geolocation = state.prefs.perm_geolocation,
        .perm_camera = state.prefs.perm_camera,
        .perm_microphone = state.prefs.perm_microphone,
        .perm_notifications = state.prefs.perm_notifications,
        .perm_autoplay = state.prefs.perm_autoplay,
        .perm_clipboard = state.prefs.perm_clipboard,
        .isolate_nss_certdb = state.prefs.isolate_nss_certdb,
        .fp_resist_fingerprinting = state.prefs.fp_resist_fingerprinting,
        .fp_canvas_noise = state.prefs.fp_canvas_noise,
        .fp_webgl_mask = state.prefs.fp_webgl_mask,
        .fp_audio_noise = state.prefs.fp_audio_noise,
        .fp_cap_hardware = state.prefs.fp_cap_hardware,
        .fp_spoof_timezone_utc = state.prefs.fp_spoof_timezone_utc,
        .image_block_all = state.prefs.image_block_all,
        .image_block_webp = state.prefs.image_block_webp,
        .image_block_avif = state.prefs.image_block_avif,
        .image_block_gif = state.prefs.image_block_gif,
        .image_block_svg = state.prefs.image_block_svg,
        .image_block_png = state.prefs.image_block_png,
        .image_block_jpeg = state.prefs.image_block_jpeg,
        .image_block_bmp_ico = state.prefs.image_block_bmp_ico,
        .image_filter_strip_accept = state.prefs.image_filter_strip_accept,
        .image_blocked_extensions = state.prefs.image_blocked_extensions,
        .block_local_network_access = state.prefs.block_local_network_access,
        .block_speculation_prefetch = state.prefs.block_speculation_prefetch,
        .harden_tls_hsts_altsvc = state.prefs.harden_tls_hsts_altsvc,
        .proxy_fail_closed = state.prefs.proxy_fail_closed,
        .strip_tracking_params = state.prefs.strip_tracking_params,
        .block_bounce_tracking = state.prefs.block_bounce_tracking,
        .container_proxy_personal = state.prefs.container_proxy_personal,
        .container_proxy_work = state.prefs.container_proxy_work,
        .container_proxy_banking = state.prefs.container_proxy_banking,
        .container_proxy_shopping = state.prefs.container_proxy_shopping,
        .ephemeral_engine_cache =
            state.ephemeral_mode || state.prefs.ephemeral_engine_cache,
        .sqlite_secure_delete = state.prefs.sqlite_secure_delete,
        .block_service_workers = state.prefs.block_service_workers,
        .jit_default_disabled = state.prefs.jit_default_disabled,
        .webgl_default_disabled = state.prefs.webgl_default_disabled,
        .jit_allowlist = state.prefs.jit_allowlist,
        .webgl_allowlist = state.prefs.webgl_allowlist,
        .matrix_firewall_enabled = state.prefs.matrix_firewall_enabled,
        .matrix_block_mask = state.prefs.matrix_block_mask,
        .matrix_allowlist = state.prefs.matrix_allowlist,
        .freeze_background_tabs = state.prefs.freeze_background_tabs,
        .block_compression_dict = state.prefs.block_compression_dict,
        .strip_auth_on_redirect = state.prefs.strip_auth_on_redirect,
        .block_csp_reports = state.prefs.block_csp_reports,
        .block_origin_trials = state.prefs.block_origin_trials,
        .block_external_protocols = state.prefs.block_external_protocols,
        .block_mixed_content = state.prefs.block_mixed_content,
        .offline_mode = state.prefs.offline_mode,
        .container_auto_purge = state.prefs.container_auto_purge,
        .force_nosniff = state.prefs.force_nosniff,
        .webrtc_hard_disable = state.prefs.webrtc_hard_disable,
        .disable_ipv6 = state.prefs.disable_ipv6,
        .block_dns_rebinding = state.prefs.block_dns_rebinding,
        .block_storage_access_api = state.prefs.block_storage_access_api,
        .block_clipboard_read = state.prefs.block_clipboard_read,
        .strip_3p_etag = state.prefs.strip_3p_etag,
        .enforce_coop_same_origin = state.prefs.enforce_coop_same_origin,
        .block_url_credentials = state.prefs.block_url_credentials,
        .tls_min_1_3 = state.prefs.tls_min_1_3,
        .cookie_max_days = state.prefs.cookie_max_days,
        .disable_shared_array_buffer = state.prefs.disable_shared_array_buffer,
        .disable_wasm_simd_gc = state.prefs.disable_wasm_simd_gc,
        .disable_media_preload = state.prefs.disable_media_preload,
        .block_mixed_forms = state.prefs.block_mixed_forms,
        .mask_os_window_title = state.prefs.mask_os_window_title,
        .v8_max_heap_mb = state.prefs.v8_max_heap_mb,
        .disallow_cross_site_referrer_relax =
            state.prefs.disallow_cross_site_referrer_relax,
        .disable_disk_code_cache = state.prefs.disable_disk_code_cache,
        .storage_quota_cap_mb = state.prefs.storage_quota_cap_mb,
        .disable_media_capture_stream =
            state.prefs.disable_media_capture_stream,
        .disable_pointer_lock = state.prefs.disable_pointer_lock,
        .block_back_hijack_beforeunload =
            state.prefs.block_back_hijack_beforeunload,
        .force_allow_paste = state.prefs.force_allow_paste,
        .force_context_menu = state.prefs.force_context_menu,
        .remote_fonts_mode = state.prefs.remote_fonts_mode,
        .inject_upgrade_insecure_requests =
            state.prefs.inject_upgrade_insecure_requests,
        .inject_baseline_csp = state.prefs.inject_baseline_csp,
        .strip_http_link_preload = state.prefs.strip_http_link_preload,
        .disable_ws_deflate = state.prefs.disable_ws_deflate,
        .strip_pac_url_path = state.prefs.strip_pac_url_path,
        .spoof_navigator_online = state.prefs.spoof_navigator_online,
        .disable_eme = state.prefs.disable_eme,
        .disable_cookie_store = state.prefs.disable_cookie_store,
        .disable_cross_tab_sync = state.prefs.disable_cross_tab_sync,
        .disable_fullscreen_api = state.prefs.disable_fullscreen_api,
        .disable_video_pip = state.prefs.disable_video_pip,
        .librejs_mode = state.prefs.librejs_mode,
        .zoom_text_only = state.prefs.zoom_text_only,
        .reader_mode =
            state.prefs.reader_mode
                ? (state.scheme == color_scheme::dark ? 1 : 2)
                : 0,
        .profile_key_file = std::move(key_file),
    };
    engine.apply_policy(pol);
  }

  void closing() {
    if (state.prefs.clear_history_on_close) {
      state.history_log.clear();
      if (!state.ephemeral_mode && !state.profile_dir.empty()) {
        storage::secure_wipe_file(std::filesystem::path(state.profile_dir) /
                                  "history.json");
      }
    }
    if (state.prefs.clear_cookies_on_close)
      engine.clear_cookies("all");
    // Flush profile BEFORE zeroing the vault key so AEAD-encrypted files stay encrypted!
    flush_profile();
    storage::vault::secure_zero_str(state.vault_profile_key_hex);
    state.vault_unlocked = false;
    engine.shutdown();
    if (!state.ephemeral_mode && state.prefs.ephemeral_engine_cache &&
        !state.profile_dir.empty()) {
      storage::secure_wipe_tree(std::filesystem::path(state.profile_dir) /
                                "engine");
      storage::secure_wipe_tree(std::filesystem::path(state.profile_dir) /
                                "content");
    } else if (!state.ephemeral_mode && state.prefs.disable_disk_code_cache &&
               !state.profile_dir.empty()) {
      // Critique #74: securely wipe any leftover plaintext V8 JS/WASM Code Cache
      // or GPU shader disk cache artifacts even on persistent profiles.
      for (const char *root_sub : {"engine", "content"}) {
        const auto eng = std::filesystem::path(state.profile_dir) / root_sub;
        storage::secure_wipe_tree(eng / "Code Cache");
        storage::secure_wipe_tree(eng / "Default" / "Code Cache");
        storage::secure_wipe_tree(eng / "GPUCache");
        storage::secure_wipe_tree(eng / "Default" / "GPUCache");
        storage::secure_wipe_tree(eng / "GrShaderCache");
      }
    }
  }

  void record_history(const std::string &title, const std::string &url) {
    if (!state.prefs.save_history || url.empty() || url == "about:blank" ||
        is_internal_page(url))
      return;
    if (!state.history_log.empty() && state.history_log.front().url == url) {
      if (!title.empty())
        state.history_log.front().title = title;
      mark_dirty();
      return;
    }
    state.history_log.insert(state.history_log.begin(),
                             history_entry{title.empty() ? url : title, url});
    if (state.history_log.size() > 256)
      state.history_log.resize(256);
    mark_dirty();
  }

  void dismiss_overlays() {
    state.app_menu_open = false;
    state.identity_popup_open = false;
    state.downloads_popup_open = false;
    state.tab_tray_open = false;
    state.page_actions_open = false;
    state.confirm_close_tabs_open = false;
    state.ext_menu_open = false;
    if (!state.active_ext_popup_uuid.empty()) {
      engine.close_extension_popup();
      state.active_ext_popup_uuid.clear();
      state.active_ext_popup_title.clear();
    }
    state.urlbar_open = false;
    state.context_menu = {};
    state.forced_preview_tab.reset();
    state.active_prefs_dialog = prefs_dialog::none;
    pb_platform_set_text_input(0);
  }

  static std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
      if (c == '"') out += "\\\"";
      else if (c == '\\') out += "\\\\";
      else if (c == '\n') out += "\\n";
      else if (c == '\r') out += "\\r";
      else if (c == '\t') out += "\\t";
      else if (c >= 0x20u) out.push_back(static_cast<char>(c));
    }
    out.push_back('"');
    return out;
  }

  static std::string_view container_cookie_store_id(tab_container c) noexcept {
    switch (c) {
    case tab_container::personal: return "firefox-container-1";
    case tab_container::work: return "firefox-container-2";
    case tab_container::banking: return "firefox-container-3";
    case tab_container::shopping: return "firefox-container-4";
    default: return "firefox-default";
    }
  }

  static tab_container container_from_cookie_store_id(std::string_view id) noexcept {
    if (id == "firefox-container-1") return tab_container::personal;
    if (id == "firefox-container-2") return tab_container::work;
    if (id == "firefox-container-3") return tab_container::banking;
    if (id == "firefox-container-4") return tab_container::shopping;
    return tab_container::none;
  }

  void sync_extension_tabs_json() {
    if (!engine.is_live())
      return;
    std::string j = "[";
    for (std::size_t i = 0; i < state.tabs.size(); ++i) {
      const tab &t = state.tabs[i];
      if (i > 0) j.push_back(',');
      j += "{\"id\":" + std::to_string(t.id.value);
      j += ",\"index\":" + std::to_string(i);
      j += ",\"windowId\":1";
      j += ",\"active\":" + std::string(t.id == state.active_tab ? "true" : "false");
      j += ",\"pinned\":" + std::string(t.pinned ? "true" : "false");
      j += ",\"url\":" + json_escape(t.url);
      j += ",\"title\":" + json_escape(t.title);
      j += ",\"status\":" + std::string(t.loading ? "\"loading\"" : "\"complete\"");
      j += ",\"cookieStoreId\":" + json_escape(container_cookie_store_id(t.container));
      j.push_back('}');
    }
    j.push_back(']');
    if (j != last_ext_tabs_json) {
      last_ext_tabs_json = j;
      engine.sync_extension_tabs(j);
    }

    std::string bj = "[";
    for (std::size_t i = 0; i < state.bookmarks.size(); ++i) {
      const auto &b = state.bookmarks[i];
      if (i > 0) bj.push_back(',');
      bj += "{\"id\":\"bm_" + std::to_string(i + 1) + "\",\"title\":" +
            json_escape(b.title) + ",\"url\":" + json_escape(b.url) + "}";
    }
    bj.push_back(']');
    if (bj != last_ext_bookmarks_json) {
      last_ext_bookmarks_json = bj;
      engine.sync_extension_bookmarks(bj);
    }

    std::string hj = "[";
    const std::size_t h_max = std::min<std::size_t>(state.history_log.size(), 64);
    for (std::size_t i = 0; i < h_max; ++i) {
      const auto &h = state.history_log[i];
      if (i > 0) hj.push_back(',');
      hj += "{\"id\":\"h_" + std::to_string(i + 1) + "\",\"title\":" +
            json_escape(h.title) + ",\"url\":" + json_escape(h.url) +
            ",\"visitCount\":1}";
    }
    hj.push_back(']');
    if (hj != last_ext_history_json) {
      last_ext_history_json = hj;
      engine.sync_extension_history(hj);
    }
  }

  static std::string extract_json_str(std::string_view json, std::string_view key) {
    const std::string pat = "\"" + std::string(key) + "\":\"";
    const std::size_t p = json.find(pat);
    if (p == std::string_view::npos)
      return {};
    std::size_t i = p + pat.size();
    std::string out;
    while (i < json.size() && json[i] != '"') {
      if (json[i] == '\\' && i + 1 < json.size()) {
        ++i;
        if (json[i] == 'n') out.push_back('\n');
        else if (json[i] == 't') out.push_back('\t');
        else out.push_back(json[i]);
      } else {
        out.push_back(json[i]);
      }
      ++i;
    }
    return out;
  }

  static std::int64_t extract_json_int(std::string_view json, std::string_view key,
                                       std::int64_t def = -1) {
    const std::string pat = "\"" + std::string(key) + "\":";
    const std::size_t p = json.find(pat);
    if (p == std::string_view::npos)
      return def;
    std::size_t i = p + pat.size();
    while (i < json.size() && (json[i] == ' ' || json[i] == '['))
      ++i;
    std::int64_t val = def;
    const auto [end, ec] =
        std::from_chars(json.data() + i, json.data() + json.size(), val);
    return ec == std::errc{} ? val : def;
  }

  void process_extension_actions() {
    for (int iter = 0; iter < 8; ++iter) {
      const auto raw = engine.poll_extension_action();
      if (!raw)
        break;
      const std::string_view j = *raw;
      const std::string op = extract_json_str(j, "op");
      const std::string uuid = extract_json_str(j, "uuid");
      if (op == "tabs.create") {
        const std::string url = extract_json_str(j, "url");
        const std::string csid = extract_json_str(j, "cookieStoreId");
        apply_request(new_tab{url, container_from_cookie_store_id(csid)});
      } else if (op == "tabs.update") {
        const std::int64_t tid = extract_json_int(j, "tabId", -1);
        const std::string url = extract_json_str(j, "url");
        if (tid > 0 && j.find("\"active\":true") != std::string_view::npos)
          apply_request(select_tab{tab_id{static_cast<std::uint64_t>(tid)}});
        if (!url.empty()) {
          if (tid > 0)
            apply_request(select_tab{tab_id{static_cast<std::uint64_t>(tid)}});
          navigate_active(url);
        }
      } else if (op == "tabs.remove") {
        const std::int64_t tid = extract_json_int(j, "tabIds", -1);
        if (tid > 0)
          apply_request(close_tab{tab_id{static_cast<std::uint64_t>(tid)}});
      } else if (op == "tabs.reload") {
        apply_request(reload_tab{});
      } else if (op == "tabs.goBack") {
        apply_request(go_back{});
      } else if (op == "tabs.goForward") {
        apply_request(go_forward{});
      } else if (op == "tabs.duplicate") {
        const std::int64_t tid = extract_json_int(j, "tabId", -1);
        apply_request(duplicate_tab{
            tid > 0 ? tab_id{static_cast<std::uint64_t>(tid)} : state.active_tab});
      } else if (op == "runtime.openOptionsPage") {
        apply_request(open_extension_options{uuid});
      } else if (op == "open_popup") {
        apply_request(activate_extension_action{uuid});
      } else if (op == "bookmarks.create") {
        const std::string title = extract_json_str(j, "title");
        const std::string url = extract_json_str(j, "url");
        if (!url.empty()) {
          state.bookmarks.push_back(
              bookmark_item{title.empty() ? url : title, url});
          mark_dirty();
        }
      } else if (op == "history.deleteAll") {
        apply_request(clear_history{});
      } else if (op == "notifications.create") {
        const std::string title = extract_json_str(j, "title");
        const std::string msg = extract_json_str(j, "message");
        if (!title.empty() || !msg.empty())
          state.status_text = title.empty() ? msg : (title + ": " + msg);
      }
    }
  }

  void normalize_tab_order() {
    std::stable_partition(state.tabs.begin(), state.tabs.end(),
                          [](const tab &t) { return t.pinned; });
  }

  void open_or_focus_internal(std::string_view url, std::string_view title) {
    dismiss_overlays();
    for (const tab &one : state.tabs) {
      if (one.url == url) {
        state.active_tab = one.id;
        state.status_text = one.url;
        mark_dirty();
        return;
      }
    }
    const tab_id id{state.next_tab_id++};
    const std::string u(url);
    state.tabs.push_back(tab{.id = id,
                             .title = std::string(title),
                             .url = u,
                             .history = {u},
                             .history_index = 0,
                             .secure = true});
    state.active_tab = id;
    state.status_text.clear();
    mark_dirty();
  }

  void navigate_active(std::string target) {
    if (target.empty())
      return;
    if (const auto sc = parse_search_shortcut(target)) {
      target = build_search_url(sc->engine, sc->query);
    } else {
      const bool looks_like_url =
          target.find("://") != std::string::npos ||
          target.starts_with("about:") || target.starts_with("data:") ||
          (target.find(' ') == std::string::npos &&
           (target.find('.') != std::string::npos ||
            target.starts_with("localhost")));
      if (!looks_like_url) {
        const std::string_view eff_eng =
            (!state.engine_has_js && state.prefs.search_engine == "duckduckgo")
                ? std::string_view("duckduckgo-html")
                : std::string_view(state.prefs.search_engine);
        target = build_search_url(eff_eng, target);
      } else if (target.find("://") == std::string::npos &&
                 !target.starts_with("about:") && !target.starts_with("data:")) {
        target = "https://" + target;
      } else if (state.prefs.https_only && target.starts_with("http://") &&
                 !target.starts_with("http://localhost") &&
                 !target.starts_with("http://127.") &&
                 !target.starts_with("http://[::1]")) {
        target = "https://" + target.substr(7);
      }
    }

    if (tab *active = state.current_tab()) {
      if (active->history_index + 1 < active->history.size())
        active->history.resize(active->history_index + 1);
      active->history.push_back(target);
      active->history_index = active->history.size() - 1;
      active->url = target;
      active->title = is_internal_page(target)
                          ? std::string(internal_page_title(target))
                          : target;
      active->secure =
          target.starts_with("https://") || target.starts_with("about:") ||
          target.starts_with("moz-extension://");
      state.status_text = is_internal_page(target) ? std::string{} : target;
      dismiss_overlays();
      scene.clearFocus();
      record_history(active->title, target);
      if (!is_internal_page(active->url))
        engine.navigate(active->id, active->url, static_cast<int>(initial_width),
                        std::max(200, static_cast<int>(initial_height) - 113),
                        active->container);
      mark_dirty();
    }
  }

  void apply_request(const request &one) {
    spl::visit(
        spl::overloaded{
            [&](const select_tab &r) {
              state.active_tab = r.id;
              dismiss_overlays();
              if (const tab *active = state.current_tab()) {
                state.status_text =
                    is_internal_page(active->url) ? std::string{} : active->url;
                if (!is_internal_page(active->url)) {
                  engine.ensure_tab(
                      active->id, active->url, static_cast<int>(initial_width),
                      std::max(200, static_cast<int>(initial_height) - 113),
                      active->container);
                }
              }
              mark_dirty();
            },
            [&](const new_tab &r) {
              const tab_id id{state.next_tab_id++};
              const std::string target =
                  r.url.empty()
                      ? (state.prefs.newtab_use_home ? "about:newtab"
                                                     : "about:blank")
                      : r.url;
              state.tabs.push_back(tab{.id = id,
                                       .title = is_internal_page(target)
                                                    ? std::string(
                                                          internal_page_title(
                                                              target))
                                                    : (target == "about:blank"
                                                           ? "New Tab"
                                                           : target),
                                       .url = target,
                                       .history = {target},
                                       .history_index = 0,
                                       .secure = target.starts_with("https://") ||
                                                 target.starts_with("about:"),
                                       .zoom_percent =
                                           state.prefs.default_zoom_percent,
                                       .container = r.container});
              if (state.prefs.switch_to_new_tabs || r.url.empty()) {
                state.active_tab = id;
                state.status_text =
                    is_internal_page(target) ? std::string{} : target;
              }
              dismiss_overlays();
              if (!is_internal_page(target)) {
                engine.ensure_tab(
                    id, target, static_cast<int>(initial_width),
                    std::max(200, static_cast<int>(initial_height) - 113),
                    r.container);
                if (state.prefs.default_zoom_percent != 100)
                  engine.set_zoom(id, state.prefs.default_zoom_percent);
              }
              mark_dirty();
            },
            [&](const close_tab &r) {
              if (state.tabs.size() <= 1)
                return;
              engine.close_tab(r.id);
              std::size_t removed = state.tabs.size();
              tab_container closed_container = tab_container::none;
              for (std::size_t i = 0; i < state.tabs.size(); ++i) {
                if (state.tabs[i].id == r.id) {
                  removed = i;
                  closed_container = state.tabs[i].container;
                  state.recently_closed.push_back(state.tabs[i]);
                  if (state.recently_closed.size() > 16)
                    state.recently_closed.erase(state.recently_closed.begin());
                  state.tabs.erase(state.tabs.begin() +
                                   static_cast<std::ptrdiff_t>(i));
                  break;
                }
              }
              // Wave 2 (#39): Auto-purge container cookies/cache when its last
              // tab closes (built-in Cookie AutoDelete / Container Auto-Purge).
              if (state.prefs.container_auto_purge &&
                  closed_container != tab_container::none) {
                bool still_open = false;
                for (const auto &t : state.tabs) {
                  if (t.container == closed_container) {
                    still_open = true;
                    break;
                  }
                }
                if (!still_open) {
                  const std::string ckey(container_key(closed_container));
                  engine.clear_cookies(ckey);
                  state.privacy_feedback =
                      "Auto-purged cookies & cache for closed container: " + ckey;
                }
              }
              if (removed < state.tabs.size() && state.active_tab == r.id)
                state.active_tab = state.tabs[removed].id;
              else if (state.active_tab == r.id)
                state.active_tab = state.tabs.back().id;
              state.context_menu = {};
              mark_dirty();
            },
            [&](const pin_tab &r) {
              if (tab *t = state.find_tab(r.id)) {
                t->pinned = !t->pinned;
                normalize_tab_order();
                mark_dirty();
              }
              state.context_menu = {};
            },
            [&](const duplicate_tab &r) {
              const tab *src = state.find_tab(r.id);
              if (!src)
                return;
              tab copy = *src;
              copy.id = tab_id{state.next_tab_id++};
              copy.pinned = false;
              copy.last_context_menu_rev = 0;
              copy.last_popup_rev = 0;
              state.tabs.push_back(copy);
              state.active_tab = copy.id;
              dismiss_overlays();
              if (!is_internal_page(copy.url)) {
                engine.ensure_tab(
                    copy.id, copy.url, static_cast<int>(initial_width),
                    std::max(200, static_cast<int>(initial_height) - 113),
                    copy.container);
              }
              mark_dirty();
            },
            [&](const move_tab &r) {
              if (r.delta == 0)
                return;
              std::size_t idx = state.tabs.size();
              for (std::size_t i = 0; i < state.tabs.size(); ++i) {
                if (state.tabs[i].id == r.id) {
                  idx = i;
                  break;
                }
              }
              if (idx >= state.tabs.size())
                return;
              const int target_i =
                  static_cast<int>(idx) + (r.delta > 0 ? 1 : -1);
              if (target_i < 0 ||
                  target_i >= static_cast<int>(state.tabs.size()))
                return;
              const auto dst = static_cast<std::size_t>(target_i);
              if (state.tabs[idx].pinned != state.tabs[dst].pinned)
                return;
              std::swap(state.tabs[idx], state.tabs[dst]);
              state.context_menu = {};
              mark_dirty();
            },
            [&](const cycle_tab_container &r) {
              if (!state.prefs.enable_container_tabs) {
                state.privacy_feedback =
                    "Container tabs are disabled in Settings -> Tabs";
                return;
              }
              if (tab *t = state.find_tab(r.id)) {
                t->container = next_container(t->container);
                t->last_context_menu_rev = 0;
                t->last_popup_rev = 0;
                // Recreate the Chromium tab under the new isolated request context.
                engine.close_tab(t->id);
                if (!is_internal_page(t->url)) {
                  engine.ensure_tab(
                      t->id, t->url, static_cast<int>(initial_width),
                      std::max(200, static_cast<int>(initial_height) - 113),
                      t->container);
                }
                mark_dirty();
              }
              state.context_menu = {};
            },
            [&](const close_other_tabs &r) {
              std::size_t others = 0;
              for (const tab &t : state.tabs)
                if (t.id != r.keep_id && !t.pinned)
                  ++others;
              if (state.prefs.confirm_close_multiple_tabs && others > 1) {
                dismiss_overlays();
                state.confirm_close_tabs_open = true;
                state.confirm_close_kind = 1;
                state.confirm_close_keep_id = r.keep_id;
                return;
              }
              for (const tab &t : state.tabs) {
                if (t.id != r.keep_id && !t.pinned)
                  engine.close_tab(t.id);
              }
              std::erase_if(state.tabs, [&](const tab &t) {
                return t.id != r.keep_id && !t.pinned;
              });
              state.active_tab = r.keep_id;
              state.context_menu = {};
              mark_dirty();
            },
            [&](const reopen_closed_tab &) {
              if (state.recently_closed.empty())
                return;
              tab restored = std::move(state.recently_closed.back());
              state.recently_closed.pop_back();
              restored.id = tab_id{state.next_tab_id++};
              restored.last_context_menu_rev = 0;
              restored.last_popup_rev = 0;
              state.tabs.push_back(restored);
              normalize_tab_order();
              state.active_tab = restored.id;
              if (!is_internal_page(restored.url)) {
                engine.ensure_tab(
                    restored.id, restored.url, static_cast<int>(initial_width),
                    std::max(200, static_cast<int>(initial_height) - 113),
                    restored.container);
              }
              mark_dirty();
            },
            [&](const cycle_tab &r) {
              if (state.tabs.size() <= 1)
                return;
              std::size_t idx = 0;
              for (std::size_t i = 0; i < state.tabs.size(); ++i)
                if (state.tabs[i].id == state.active_tab)
                  idx = i;
              const std::size_t n = state.tabs.size();
              const std::size_t next =
                  (idx + n + static_cast<std::size_t>(r.delta >= 0 ? 1 : -1)) %
                  n;
              state.active_tab = state.tabs[next].id;
              dismiss_overlays();
              const tab &active = state.tabs[next];
              state.status_text =
                  is_internal_page(active.url) ? std::string{} : active.url;
              if (!is_internal_page(active.url)) {
                engine.ensure_tab(
                    active.id, active.url, static_cast<int>(initial_width),
                    std::max(200, static_cast<int>(initial_height) - 113),
                    active.container);
              }
              mark_dirty();
            },
            [&](const scroll_tabs &r) {
              state.tab_scroll_offset =
                  std::max(0, state.tab_scroll_offset + r.delta);
            },
            [&](const go_back &) {
              state.context_menu = {};
              if (tab *active = state.current_tab()) {
                if (engine.is_live() && !is_internal_page(active->url)) {
                  engine.go_back(active->id);
                } else if (active->can_go_back()) {
                  --active->history_index;
                  active->url = active->history[active->history_index];
                  active->title = active->url;
                  state.status_text = active->url;
                }
              }
            },
            [&](const go_forward &) {
              state.context_menu = {};
              if (tab *active = state.current_tab()) {
                if (engine.is_live() && !is_internal_page(active->url)) {
                  engine.go_forward(active->id);
                } else if (active->can_go_forward()) {
                  ++active->history_index;
                  active->url = active->history[active->history_index];
                  active->title = active->url;
                  state.status_text = active->url;
                }
              }
            },
            [&](const go_home &) {
              const std::string target = state.prefs.homepage_url.empty()
                                             ? "about:newtab"
                                             : state.prefs.homepage_url;
              navigate_active(target);
            },
            [&](const reload_tab &) {
              state.context_menu = {};
              if (const tab *active = state.current_tab();
                  active && !is_internal_page(active->url))
                engine.reload(active->id);
            },
            [&](const stop_load &) {
              if (const tab *active = state.current_tab())
                engine.stop_load(active->id);
            },
            [&](const navigate &r) { navigate_active(r.input); },
            [&](const search_submit &r) {
              if (!r.query.empty())
                navigate_active(
                    build_search_url(state.prefs.search_engine, r.query));
            },
            [&](const toggle_bookmark &) {
              state.context_menu = {};
              if (tab *active = state.current_tab()) {
                active->bookmarked = !active->bookmarked;
                if (active->bookmarked) {
                  bool exists = false;
                  for (const auto &bm : state.bookmarks)
                    if (bm.url == active->url)
                      exists = true;
                  if (!exists)
                    state.bookmarks.push_back(
                        {active->title.empty() ? active->url : active->title,
                         active->url});
                } else {
                  std::erase_if(state.bookmarks, [&](const bookmark_item &bm) {
                    return bm.url == active->url;
                  });
                }
                mark_dirty();
              }
            },
            [&](const toggle_bookmarks_bar &) {
              state.show_bookmarks_bar = !state.show_bookmarks_bar;
              state.app_menu_open = false;
              mark_dirty();
            },
            [&](const toggle_sidebar &) {
              if (state.vertical_tabs) {
                state.sidebar_expanded = !state.sidebar_expanded;
              } else {
                state.sidebar_open = !state.sidebar_open;
                if (state.sidebar_open &&
                    state.active_sidebar_panel == sidebar_panel::none)
                  state.active_sidebar_panel = sidebar_panel::bookmarks;
                else if (!state.sidebar_open)
                  state.active_sidebar_panel = sidebar_panel::none;
              }
              state.app_menu_open = false;
              mark_dirty();
            },
            [&](const toggle_sidebar_expand &) {
              state.sidebar_expanded = !state.sidebar_expanded;
              mark_dirty();
            },
            [&](const toggle_vertical_tabs &) {
              state.vertical_tabs = !state.vertical_tabs;
              if (state.vertical_tabs) {
                state.sidebar_open = true;
                state.sidebar_expanded = true;
              }
              dismiss_overlays();
              mark_dirty();
            },
            [&](const set_vertical_tabs &r) {
              state.vertical_tabs = r.enabled;
              if (state.vertical_tabs) {
                state.sidebar_open = true;
                state.sidebar_expanded = true;
              }
              mark_dirty();
            },
            [&](const set_sidebar_panel &r) {
              if (state.active_sidebar_panel == r.panel) {
                state.active_sidebar_panel = sidebar_panel::none;
                if (!state.vertical_tabs)
                  state.sidebar_open = false;
              } else {
                state.active_sidebar_panel = r.panel;
                state.sidebar_open =
                    (r.panel != sidebar_panel::none) || state.vertical_tabs;
              }
              state.app_menu_open = false;
            },
            [&](const toggle_app_menu &) {
              const bool next = !state.app_menu_open;
              dismiss_overlays();
              state.app_menu_open = next;
            },
            [&](const toggle_identity_popup &) {
              const bool next = !state.identity_popup_open;
              dismiss_overlays();
              state.identity_popup_open = next;
            },
            [&](const toggle_downloads_popup &) {
              const bool next = !state.downloads_popup_open;
              dismiss_overlays();
              state.downloads_popup_open = next;
            },
            [&](const toggle_tab_tray &) {
              const bool next = !state.tab_tray_open;
              dismiss_overlays();
              state.tab_tray_open = next;
            },
            [&](const toggle_pref_android_bottom_bar &) {
              state.prefs.android_bottom_toolbar =
                  !state.prefs.android_bottom_toolbar;
              state.privacy_feedback =
                  state.prefs.android_bottom_toolbar
                      ? "Android bottom mobile toolbar enabled (Fenix layout)."
                      : "Desktop top toolbar layout enabled on Android.";
              mark_dirty();
            },
            [&](const android_back &) {
              const bool had_overlay =
                  state.tab_tray_open || state.app_menu_open ||
                  state.identity_popup_open || state.downloads_popup_open ||
                  state.ext_menu_open || !state.active_ext_popup_uuid.empty() ||
                  state.urlbar_open || state.context_menu.open() ||
                  state.active_prefs_dialog != prefs_dialog::none ||
                  state.find.open ||
                  state.active_sidebar_panel != sidebar_panel::none;
              if (had_overlay) {
                dismiss_overlays();
                state.find.open = false;
                state.active_sidebar_panel = sidebar_panel::none;
                scene.clearFocus();
                return;
              }
              if (const tab *active = state.current_tab()) {
                if (active->can_go_back()) {
                  apply_request(go_back{});
                  return;
                }
                if (is_internal_page(active->url) && state.tabs.size() > 1) {
                  apply_request(close_tab{active->id});
                  return;
                }
              }
            },
            [&](const open_urlbar &) {
              dismiss_overlays();
              state.urlbar_open = true;
              scene.focus(scene.root().url_input());
              pb_platform_set_text_input(1);
            },
            [&](const close_urlbar &) {
              state.urlbar_open = false;
              scene.clearFocus();
              pb_platform_set_text_input(0);
            },
            [&](const open_tab_context_menu &r) {
              dismiss_overlays();
              state.context_menu = context_menu_state{
                  .kind = context_menu_kind::tab,
                  .x = r.x,
                  .y = r.y,
                  .target_tab = r.id,
              };
            },
            [&](const open_page_context_menu &r) {
              dismiss_overlays();
              state.context_menu = context_menu_state{
                  .kind = context_menu_kind::page,
                  .x = r.x,
                  .y = r.y,
                  .target_tab = state.active_tab,
                  .link_url = r.link_url,
                  .selection = r.selection,
                  .is_editable = r.is_editable,
              };
            },
            [&](const copy_text &r) {
              pb_clipboard_set_text(r.text.c_str());
              state.context_menu = {};
            },
            [&](const page_copy &) {
              if (const tab *active = state.current_tab())
                engine.copy(active->id);
              state.context_menu = {};
            },
            [&](const page_paste &) {
              if (const tab *active = state.current_tab())
                engine.paste(active->id);
              state.context_menu = {};
            },
            [&](const page_select_all &) {
              if (const tab *active = state.current_tab())
                engine.select_all(active->id);
              state.context_menu = {};
            },
            [&](const toggle_find &) {
              state.find.open = !state.find.open;
              if (!state.find.open) {
                if (const tab *active = state.current_tab())
                  engine.stop_find(active->id);
              }
              dismiss_overlays();
            },
            [&](const close_find &) {
              state.find.open = false;
              if (const tab *active = state.current_tab())
                engine.stop_find(active->id);
            },
            [&](const find_query_submit &r) {
              state.find.query = r.query;
              if (const tab *active = state.current_tab();
                  active && engine.is_live() && !is_internal_page(active->url)) {
                if (r.query.empty())
                  engine.stop_find(active->id);
                else
                  engine.find(active->id, r.query, true, state.find.match_case,
                              false);
              } else {
                state.find.current_match = r.query.empty() ? 0 : 1;
                state.find.total_matches = r.query.empty() ? 0 : 1;
              }
            },
            [&](const find_step &r) {
              if (const tab *active = state.current_tab();
                  active && engine.is_live() && !state.find.query.empty() &&
                  !is_internal_page(active->url)) {
                engine.find(active->id, state.find.query, r.forward,
                            state.find.match_case, true);
                return;
              }
              if (state.find.total_matches <= 0)
                return;
              if (r.forward)
                state.find.current_match =
                    (state.find.current_match % state.find.total_matches) + 1;
              else
                state.find.current_match =
                    state.find.current_match > 1 ? state.find.current_match - 1
                                                 : state.find.total_matches;
            },
            [&](const toggle_find_opt &r) {
              switch (r.opt) {
              case find_option::highlight_all:
                state.find.highlight_all = !state.find.highlight_all;
                break;
              case find_option::match_case:
                state.find.match_case = !state.find.match_case;
                break;
              case find_option::match_diacritics:
                state.find.match_diacritics = !state.find.match_diacritics;
                break;
              case find_option::whole_words:
                state.find.whole_words = !state.find.whole_words;
                break;
              }
            },
            [&](const close_popups &) {
              dismiss_overlays();
              scene.clearFocus();
            },
            [&](const set_era &r) {
              state.era = r.era;
              state.app_menu_open = false;
              mark_dirty();
            },
            [&](const set_density &r) {
              state.density = r.density;
              mark_dirty();
            },
            [&](const set_scheme &r) {
              state.scheme = r.scheme;
              mark_dirty();
            },
            [&](const toggle_scheme &) {
              state.scheme = state.scheme == color_scheme::dark
                                 ? color_scheme::light
                                 : color_scheme::dark;
              state.app_menu_open = false;
              mark_dirty();
            },
            [&](const zoom_change &r) {
              if (tab *active = state.current_tab()) {
                active->zoom_percent =
                    r.delta == 0 ? 100
                                 : std::clamp(active->zoom_percent + r.delta,
                                              30, 300);
                if (!is_internal_page(active->url))
                  engine.set_zoom(active->id, active->zoom_percent);
                mark_dirty();
              }
            },
            [&](const open_settings &) {
              open_or_focus_internal("about:preferences", "Settings");
            },
            [&](const open_about_config &) {
              open_or_focus_internal("about:config", "Advanced Preferences");
            },
            [&](const open_addons &) {
              open_or_focus_internal("about:addons", "Add-ons Manager");
            },
            [&](const toggle_ext_menu &) {
              const bool next = !state.ext_menu_open;
              dismiss_overlays();
              state.ext_menu_open = next;
            },
            [&](const install_extension &r) {
              std::string path = r.path;
              while (!path.empty() &&
                     (path.front() == ' ' || path.front() == '\t' ||
                      path.front() == '"' || path.front() == '\''))
                path.erase(path.begin());
              while (!path.empty() &&
                     (path.back() == ' ' || path.back() == '\t' ||
                      path.back() == '"' || path.back() == '\''))
                path.pop_back();
              std::string uuid, err;
              if (engine.install_extension(path, uuid, err)) {
                state.extensions = engine.poll_extensions();
                std::string installed_name = uuid;
                for (const auto &e : state.extensions)
                  if (e.uuid == uuid)
                    installed_name = e.name + " v" + e.version;
                state.ext_status_msg =
                    "Installed Firefox add-on: " + installed_name +
                    " (moz-extension://" + uuid + "/)";
              } else {
                state.ext_status_msg =
                    err.empty() ? "Failed to install Firefox extension"
                                : ("Install failed: " + err);
              }
            },
            [&](const toggle_extension_enabled &r) {
              if (!r.enabled && state.active_ext_popup_uuid == r.uuid) {
                engine.close_extension_popup();
                state.active_ext_popup_uuid.clear();
                state.active_ext_popup_title.clear();
              }
              engine.set_extension_enabled(r.uuid, r.enabled);
              state.extensions = engine.poll_extensions();
              state.ext_status_msg = r.enabled
                                         ? "Extension enabled (runtime active)"
                                         : "Extension disabled";
            },
            [&](const remove_extension &r) {
              if (state.active_ext_popup_uuid == r.uuid) {
                engine.close_extension_popup();
                state.active_ext_popup_uuid.clear();
                state.active_ext_popup_title.clear();
              }
              engine.remove_extension(r.uuid);
              state.extensions = engine.poll_extensions();
              state.ext_status_msg = "Extension removed from profile";
            },
            [&](const activate_extension_action &r) {
              const bool was_same = (state.active_ext_popup_uuid == r.uuid);
              dismiss_overlays();
              if (was_same)
                return;
              const extension_entry *found = nullptr;
              for (const auto &e : state.extensions) {
                if (e.uuid == r.uuid && e.enabled) {
                  found = &e;
                  break;
                }
              }
              if (!found)
                return;
              if (!found->popup_url.empty()) {
                if (engine.open_extension_popup(found->uuid, 380, 460)) {
                  state.active_ext_popup_uuid = found->uuid;
                  state.active_ext_popup_title =
                      found->action_title.empty() ? found->name
                                                  : found->action_title;
                }
              } else {
                engine.trigger_extension_action(found->uuid, state.active_tab);
              }
            },
            [&](const open_extension_options &r) {
              for (const auto &e : state.extensions) {
                if (e.uuid == r.uuid && !e.options_url.empty()) {
                  apply_request(new_tab{e.options_url, tab_container::none});
                  return;
                }
              }
            },
            [&](const close_extension_popup &) {
              engine.close_extension_popup();
              state.active_ext_popup_uuid.clear();
              state.active_ext_popup_title.clear();
            },
            [&](const click_extension_menu &r) {
              const tab *active = state.current_tab();
              const std::string purl = active ? active->url : std::string{};
              const std::string lurl = state.context_menu.link_url;
              const std::string sel = state.context_menu.selection;
              state.context_menu = {};
              engine.click_extension_menu(r.uuid, r.menu_id, state.active_tab,
                                          purl, lurl, sel);
            },
            [&](const set_prefs_section &r) {
              state.prefs_section = r.section;
              ++state.prefs_section_rev;
              state.active_prefs_dialog = prefs_dialog::none;
              if (const tab *active = state.current_tab();
                  active && active->url != "about:preferences") {
                open_or_focus_internal("about:preferences", "Settings");
              }
            },
            [&](const open_prefs_dialog &r) {
              dismiss_overlays();
              seed_dialog_draft(r.dialog, r.preset_history);
            },
            [&](const close_prefs_dialog &) {
              state.active_prefs_dialog = prefs_dialog::none;
              scene.clearFocus();
            },
            [&](const set_draft_proxy_mode &r) {
              state.draft_proxy_mode = std::clamp(r.mode, 0, 4);
            },
            [&](const toggle_draft_proxy_https_sharing &) {
              state.draft_proxy_https_sharing = !state.draft_proxy_https_sharing;
            },
            [&](const set_draft_proxy_socks_version &r) {
              state.draft_proxy_socks_version = (r.version == 4) ? 4 : 5;
            },
            [&](const toggle_draft_proxy_autologin &) {
              state.draft_proxy_autologin = !state.draft_proxy_autologin;
            },
            [&](const toggle_draft_proxy_socks_remote_dns &) {
              state.draft_proxy_socks_remote_dns =
                  !state.draft_proxy_socks_remote_dns;
            },
            [&](const commit_connection_settings &r) {
              state.prefs.proxy_mode = std::clamp(r.mode, 0, 4);
              state.prefs.proxy_http_host = r.http_host;
              state.prefs.proxy_http_port = std::clamp(r.http_port, 0, 65535);
              state.prefs.proxy_https_sharing = r.https_sharing;
              state.prefs.proxy_https_host = r.https_host;
              state.prefs.proxy_https_port = std::clamp(r.https_port, 0, 65535);
              state.prefs.proxy_socks_host = r.socks_host;
              state.prefs.proxy_socks_port = std::clamp(r.socks_port, 0, 65535);
              state.prefs.proxy_socks_version = (r.socks_version == 4) ? 4 : 5;
              state.prefs.proxy_pac_url = r.pac_url;
              state.prefs.proxy_bypass_list = r.bypass_list;
              state.prefs.proxy_autologin = r.autologin;
              state.prefs.proxy_socks_remote_dns = r.socks_remote_dns;
              state.prefs.proxy_server = build_chromium_proxy_rules(state.prefs);
              sync_engine_policy();
              state.privacy_feedback =
                  "Connection Settings applied: " +
                  proxy_summary_line(state.prefs);
              if (r.close_dialog) {
                state.active_prefs_dialog = prefs_dialog::none;
                scene.clearFocus();
              }
              mark_dirty();
            },
            [&](const cycle_font_serif &) {
              static constexpr std::array<const char *, 5> kFonts{
                  "DejaVu Serif", "Liberation Serif", "Noto Serif", "Georgia",
                  "Times New Roman"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kFonts.size(); ++i)
                if (state.prefs.font_serif == kFonts[i])
                  idx = (i + 1) % kFonts.size();
              state.prefs.font_serif = kFonts[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_font_sans &) {
              static constexpr std::array<const char *, 5> kFonts{
                  "DejaVu Sans", "Inter", "Noto Sans", "Liberation Sans",
                  "Ubuntu"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kFonts.size(); ++i)
                if (state.prefs.font_sans == kFonts[i])
                  idx = (i + 1) % kFonts.size();
              state.prefs.font_sans = kFonts[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_font_monospace &) {
              static constexpr std::array<const char *, 5> kFonts{
                  "DejaVu Sans Mono", "JetBrains Mono", "Liberation Mono",
                  "Fira Code", "Noto Sans Mono"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kFonts.size(); ++i)
                if (state.prefs.font_monospace == kFonts[i])
                  idx = (i + 1) % kFonts.size();
              state.prefs.font_monospace = kFonts[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_font_monospace_size &) {
              static constexpr std::array<int, 7> kSizes{11, 12, 13, 14,
                                                         16, 18, 20};
              std::size_t idx = 2;
              for (std::size_t i = 0; i < kSizes.size(); ++i)
                if (state.prefs.font_monospace_size == kSizes[i])
                  idx = (i + 1) % kSizes.size();
              state.prefs.font_monospace_size = kSizes[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_font_min_size &) {
              static constexpr std::array<int, 7> kSizes{0,  9,  10, 12,
                                                         14, 16, 18};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kSizes.size(); ++i)
                if (state.prefs.font_min_size == kSizes[i])
                  idx = (i + 1) % kSizes.size();
              state.prefs.font_min_size = kSizes[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_fonts_allow_pages &) {
              state.prefs.fonts_allow_pages = !state.prefs.fonts_allow_pages;
              mark_dirty();
            },
            [&](const set_draft_languages &r) {
              if (!r.langs.empty())
                state.draft_accept_languages = r.langs;
            },
            [&](const commit_languages &r) {
              const std::string chosen =
                  r.langs.empty() ? state.draft_accept_languages : r.langs;
              if (!chosen.empty()) {
                state.prefs.accept_languages = chosen;
                sync_engine_policy();
                mark_dirty();
              }
              state.active_prefs_dialog = prefs_dialog::none;
              scene.clearFocus();
            },
            [&](const toggle_pref_recommended_perf &) {
              state.prefs.use_recommended_performance =
                  !state.prefs.use_recommended_performance;
              mark_dirty();
            },
            [&](const toggle_pref_hw_accel &) {
              state.prefs.hardware_acceleration =
                  !state.prefs.hardware_acceleration;
              mark_dirty();
            },
            [&](const toggle_clear_data_opt &r) {
              if (r.which == 0)
                state.clear_data_cookies = !state.clear_data_cookies;
              else if (r.which == 1)
                state.clear_data_cache = !state.clear_data_cache;
              else if (r.which == 2)
                state.clear_data_history = !state.clear_data_history;
            },
            [&](const commit_clear_data &) {
              std::string cleared;
              if (state.clear_data_cookies) {
                engine.clear_cookies("all");
                cleared += "cookies";
              }
              if (state.clear_data_cache) {
                engine.clear_cache();
                if (!cleared.empty()) cleared += ", ";
                cleared += "cached content";
              }
              if (state.clear_data_history) {
                state.history_log.clear();
                if (!state.ephemeral_mode && !state.profile_dir.empty()) {
                  storage::secure_wipe_file(
                      std::filesystem::path(state.profile_dir) /
                      "history.json");
                }
                if (!cleared.empty()) cleared += ", ";
                cleared += "history";
              }
              if (!cleared.empty()) {
                state.privacy_feedback = "Cleared: " + cleared;
                flush_profile();
              }
              state.active_prefs_dialog = prefs_dialog::none;
              scene.clearFocus();
            },
            [&](const set_draft_perm_value &r) {
              state.draft_perm_value = r.value;
            },
            [&](const commit_permission_dialog &) {
              switch (state.active_prefs_dialog) {
              case prefs_dialog::perm_location:
                state.prefs.perm_geolocation =
                    std::clamp(state.draft_perm_value, 1, 3);
                break;
              case prefs_dialog::perm_camera:
                state.prefs.perm_camera =
                    std::clamp(state.draft_perm_value, 1, 3);
                break;
              case prefs_dialog::perm_microphone:
                state.prefs.perm_microphone =
                    std::clamp(state.draft_perm_value, 1, 3);
                break;
              case prefs_dialog::perm_notifications:
                state.prefs.perm_notifications =
                    std::clamp(state.draft_perm_value, 1, 3);
                break;
              case prefs_dialog::perm_autoplay:
                state.prefs.perm_autoplay =
                    std::clamp(state.draft_perm_value, 0, 2);
                break;
              case prefs_dialog::perm_clipboard:
                state.prefs.perm_clipboard =
                    std::clamp(state.draft_perm_value, 1, 3);
                break;
              default:
                break;
              }
              sync_engine_policy();
              mark_dirty();
              state.active_prefs_dialog = prefs_dialog::none;
              scene.clearFocus();
            },
            [&](const toggle_draft_image_opt &r) {
              switch (r.which) {
              case 0:
                state.draft_image_block_all = !state.draft_image_block_all;
                break;
              case 1:
                state.draft_image_block_webp = !state.draft_image_block_webp;
                break;
              case 2:
                state.draft_image_block_avif = !state.draft_image_block_avif;
                break;
              case 3:
                state.draft_image_block_gif = !state.draft_image_block_gif;
                break;
              case 4:
                state.draft_image_block_svg = !state.draft_image_block_svg;
                break;
              case 5:
                state.draft_image_block_png = !state.draft_image_block_png;
                break;
              case 6:
                state.draft_image_block_jpeg = !state.draft_image_block_jpeg;
                break;
              case 7:
                state.draft_image_block_bmp_ico =
                    !state.draft_image_block_bmp_ico;
                break;
              case 8:
                state.draft_image_filter_strip_accept =
                    !state.draft_image_filter_strip_accept;
                break;
              default:
                break;
              }
            },
            [&](const commit_image_blocking &r) {
              state.prefs.image_block_all = state.draft_image_block_all;
              state.prefs.image_block_webp = state.draft_image_block_webp;
              state.prefs.image_block_avif = state.draft_image_block_avif;
              state.prefs.image_block_gif = state.draft_image_block_gif;
              state.prefs.image_block_svg = state.draft_image_block_svg;
              state.prefs.image_block_png = state.draft_image_block_png;
              state.prefs.image_block_jpeg = state.draft_image_block_jpeg;
              state.prefs.image_block_bmp_ico = state.draft_image_block_bmp_ico;
              state.prefs.image_filter_strip_accept =
                  state.draft_image_filter_strip_accept;
              state.prefs.image_blocked_extensions = r.custom_exts;
              sync_engine_policy();
              state.privacy_feedback =
                  "Image blocking updated: " +
                  image_blocking_summary(state.prefs);
              mark_dirty();
              state.active_prefs_dialog = prefs_dialog::none;
              scene.clearFocus();
            },
            [&](const toggle_pref_image_opt &r) {
              switch (r.which) {
              case 0:
                state.prefs.image_block_all = !state.prefs.image_block_all;
                break;
              case 1:
                state.prefs.image_block_webp = !state.prefs.image_block_webp;
                break;
              case 2:
                state.prefs.image_block_avif = !state.prefs.image_block_avif;
                break;
              case 3:
                state.prefs.image_block_gif = !state.prefs.image_block_gif;
                break;
              case 4:
                state.prefs.image_block_svg = !state.prefs.image_block_svg;
                break;
              case 5:
                state.prefs.image_block_png = !state.prefs.image_block_png;
                break;
              case 6:
                state.prefs.image_block_jpeg = !state.prefs.image_block_jpeg;
                break;
              case 7:
                state.prefs.image_block_bmp_ico =
                    !state.prefs.image_block_bmp_ico;
                break;
              case 8:
                state.prefs.image_filter_strip_accept =
                    !state.prefs.image_filter_strip_accept;
                break;
              default:
                break;
              }
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_image_blocked_extensions &r) {
              state.prefs.image_blocked_extensions = r.exts;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_restore_session &) {
              state.prefs.restore_session = !state.prefs.restore_session;
              mark_dirty();
            },
            [&](const set_default_zoom &r) {
              state.prefs.default_zoom_percent =
                  r.delta == 0
                      ? 100
                      : std::clamp(state.prefs.default_zoom_percent + r.delta,
                                   50, 200);
              if (tab *active = state.current_tab()) {
                active->zoom_percent = state.prefs.default_zoom_percent;
                if (!is_internal_page(active->url))
                  engine.set_zoom(active->id, active->zoom_percent);
              }
              mark_dirty();
            },
            [&](const toggle_pref_zoom_text_only &) {
              state.prefs.zoom_text_only = !state.prefs.zoom_text_only;
              mark_dirty();
            },
            [&](const toggle_pref_open_links_in_tabs &) {
              state.prefs.open_links_in_tabs = !state.prefs.open_links_in_tabs;
              mark_dirty();
            },
            [&](const toggle_pref_switch_to_new_tabs &) {
              state.prefs.switch_to_new_tabs = !state.prefs.switch_to_new_tabs;
              mark_dirty();
            },
            [&](const toggle_pref_confirm_close_tabs &) {
              state.prefs.confirm_close_multiple_tabs =
                  !state.prefs.confirm_close_multiple_tabs;
              mark_dirty();
            },
            [&](const toggle_pref_container_tabs &) {
              state.prefs.enable_container_tabs =
                  !state.prefs.enable_container_tabs;
              mark_dirty();
            },
            [&](const set_downloads_always_ask &r) {
              state.prefs.downloads_always_ask = r.ask;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_downloads_dir &r) {
              if (!r.dir.empty()) {
                state.prefs.downloads_dir = r.dir;
                state.prefs.downloads_always_ask = false;
                sync_engine_policy();
                mark_dirty();
              }
            },
            [&](const cycle_default_font_family &) {
              static constexpr std::array<const char *, 6> kFonts{
                  "Sans-serif", "Serif", "Monospace",
                  "Inter",      "Noto Sans", "DejaVu Sans"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kFonts.size(); ++i)
                if (state.prefs.default_font_family == kFonts[i])
                  idx = (i + 1) % kFonts.size();
              state.prefs.default_font_family = kFonts[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_default_font_size &) {
              static constexpr std::array<int, 7> kSizes{12, 14, 16, 18,
                                                         20, 22, 24};
              std::size_t idx = 2;
              for (std::size_t i = 0; i < kSizes.size(); ++i)
                if (state.prefs.default_font_size == kSizes[i])
                  idx = (i + 1) % kSizes.size();
              state.prefs.default_font_size = kSizes[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_accept_languages &) {
              static constexpr std::array<const char *, 6> kLangs{
                  "en-US,en",       "ru-RU,ru,en-US,en", "de-DE,de,en",
                  "fr-FR,fr,en",    "ja-JP,ja,en",       "es-ES,es,en"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kLangs.size(); ++i)
                if (state.prefs.accept_languages == kLangs[i])
                  idx = (i + 1) % kLangs.size();
              state.prefs.accept_languages = kLangs[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_spellcheck &) {
              state.prefs.spellcheck_enabled = !state.prefs.spellcheck_enabled;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_autoscroll &) {
              state.prefs.browsing_autoscroll =
                  !state.prefs.browsing_autoscroll;
              mark_dirty();
            },
            [&](const toggle_pref_smooth_scroll &) {
              state.prefs.browsing_smooth_scroll =
                  !state.prefs.browsing_smooth_scroll;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_caret_browsing &) {
              state.prefs.caret_browsing = !state.prefs.caret_browsing;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_find_as_you_type &) {
              state.prefs.find_as_you_type = !state.prefs.find_as_you_type;
              mark_dirty();
            },
            [&](const set_proxy_mode &r) {
              state.prefs.proxy_mode = std::clamp(r.mode, 0, 4);
              sync_engine_policy();
              state.privacy_feedback =
                  "Proxy updated: " +
                  std::string(proxy_mode_name(state.prefs.proxy_mode));
              mark_dirty();
            },
            [&](const set_proxy_server &r) {
              state.prefs.proxy_server = r.server;
              if (!r.server.empty())
                state.prefs.proxy_mode = 3;
              sync_engine_policy();
              state.privacy_feedback =
                  r.server.empty() ? "Manual proxy cleared"
                                   : ("Proxy applied live: " + r.server);
              mark_dirty();
            },
            [&](const set_doh_mode &r) {
              state.prefs.doh_mode = std::clamp(r.mode, 0, 3);
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_doh_provider &) {
              static constexpr std::array<const char *, 5> kDoh{
                  "mullvad", "mullvad-base", "quad9", "nextdns", "cloudflare"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kDoh.size(); ++i)
                if (state.prefs.doh_provider == kDoh[i])
                  idx = (i + 1) % kDoh.size();
              state.prefs.doh_provider = kDoh[idx];
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_homepage_url &r) {
              if (!r.url.empty()) {
                state.prefs.homepage_url = r.url;
                mark_dirty();
              }
            },
            [&](const set_homepage_to_current &) {
              for (const tab &t : state.tabs) {
                if (!is_internal_page(t.url) && !t.url.empty()) {
                  state.prefs.homepage_url = t.url;
                  mark_dirty();
                  break;
                }
              }
            },
            [&](const restore_home_defaults &) {
              state.prefs.homepage_url = "about:newtab";
              state.prefs.newtab_use_home = true;
              state.prefs.home_show_search = true;
              state.prefs.home_show_shortcuts = true;
              state.prefs.home_show_recent = true;
              mark_dirty();
            },
            [&](const toggle_pref_newtab_use_home &) {
              state.prefs.newtab_use_home = !state.prefs.newtab_use_home;
              mark_dirty();
            },
            [&](const set_newtab_use_home &r) {
              state.prefs.newtab_use_home = r.use_home;
              mark_dirty();
            },
            [&](const toggle_pref_home_show_search &) {
              state.prefs.home_show_search = !state.prefs.home_show_search;
              mark_dirty();
            },
            [&](const toggle_pref_home_show_shortcuts &) {
              state.prefs.home_show_shortcuts = !state.prefs.home_show_shortcuts;
              mark_dirty();
            },
            [&](const toggle_pref_home_show_recent &) {
              state.prefs.home_show_recent = !state.prefs.home_show_recent;
              mark_dirty();
            },
            [&](const set_search_engine &r) {
              if (!r.engine.empty()) {
                state.prefs.search_engine = r.engine;
                mark_dirty();
              }
            },
            [&](const cycle_search_engine &) {
              static constexpr std::array<const char *, 9> kSeq{
                  "duckduckgo",      "duckduckgo-html", "mojeek",
                  "searxng",         "startpage",       "brave",
                  "kagi",            "wikipedia",       "google"};
              std::size_t idx = 0;
              for (std::size_t i = 0; i < kSeq.size(); ++i)
                if (state.prefs.search_engine == kSeq[i])
                  idx = (i + 1) % kSeq.size();
              state.prefs.search_engine = kSeq[idx];
              mark_dirty();
            },
            [&](const toggle_pref_separate_search_bar &) {
              state.prefs.separate_search_bar = !state.prefs.separate_search_bar;
              mark_dirty();
            },
            [&](const set_separate_search_bar &r) {
              state.prefs.separate_search_bar = r.separate;
              mark_dirty();
            },
            [&](const toggle_pref_search_suggestions &) {
              state.prefs.provide_search_suggestions =
                  !state.prefs.provide_search_suggestions;
              mark_dirty();
            },
            [&](const toggle_pref_suggest_open_tabs &) {
              state.prefs.suggest_open_tabs = !state.prefs.suggest_open_tabs;
              mark_dirty();
            },
            [&](const toggle_pref_suggest_bookmarks &) {
              state.prefs.suggest_bookmarks = !state.prefs.suggest_bookmarks;
              mark_dirty();
            },
            [&](const toggle_pref_suggest_history &) {
              state.prefs.suggest_history = !state.prefs.suggest_history;
              mark_dirty();
            },
            [&](const set_tracking_protection &r) {
              state.prefs.tracking_protection = std::clamp(r.level, 0, 3);
              if (state.prefs.tracking_protection == 1) {
                state.prefs.block_tracking_content = true;
                state.prefs.block_hyperlink_auditing = true;
              } else if (state.prefs.tracking_protection == 2) {
                state.prefs.block_tracking_content = true;
                state.prefs.block_third_party_cookies = true;
                state.prefs.block_hyperlink_auditing = true;
                state.prefs.send_gpc = true;
                state.prefs.trim_referer = std::max(state.prefs.trim_referer, 1);
              }
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_block_tracking_content &) {
              state.prefs.block_tracking_content =
                  !state.prefs.block_tracking_content;
              state.prefs.tracking_protection = 3;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_https_only &) {
              state.prefs.https_only = !state.prefs.https_only;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_https_only &r) {
              state.prefs.https_only = r.enabled;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_send_dnt &) {
              state.prefs.send_dnt = !state.prefs.send_dnt;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_send_gpc &) {
              state.prefs.send_gpc = !state.prefs.send_gpc;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_referer_policy &r) {
              state.prefs.trim_referer = std::clamp(r.level, 0, 2);
              sync_engine_policy();
              mark_dirty();
            },
            [&](const cycle_history_mode &) {
              state.prefs.history_mode = (state.prefs.history_mode + 1) % 3;
              if (state.prefs.history_mode == 0) {
                state.prefs.save_history = true;
                state.prefs.clear_history_on_close = false;
              } else if (state.prefs.history_mode == 1) {
                state.prefs.save_history = false;
                state.prefs.clear_history_on_close = true;
                state.prefs.clear_cookies_on_close = true;
              }
              mark_dirty();
            },
            [&](const toggle_pref_save_history &) {
              state.prefs.save_history = !state.prefs.save_history;
              state.prefs.history_mode = 2;
              mark_dirty();
            },
            [&](const toggle_pref_clear_history_on_close &) {
              state.prefs.clear_history_on_close =
                  !state.prefs.clear_history_on_close;
              state.prefs.history_mode = 2;
              mark_dirty();
            },
            [&](const toggle_pref_clear_cookies_on_close &) {
              state.prefs.clear_cookies_on_close =
                  !state.prefs.clear_cookies_on_close;
              mark_dirty();
            },
            [&](const toggle_pref_ephemeral_cache &) {
              state.prefs.ephemeral_engine_cache =
                  !state.prefs.ephemeral_engine_cache;
              sync_engine_policy();
              state.privacy_feedback =
                  state.prefs.ephemeral_engine_cache
                      ? "Ephemeral RAM-only engine cache enabled (engine dir wiped on exit/restart)."
                      : "Persistent engine cache enabled (takes effect on restart).";
              mark_dirty();
            },
            [&](const toggle_pref_block_pings &) {
              state.prefs.block_hyperlink_auditing =
                  !state.prefs.block_hyperlink_auditing;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_block_3p_cookies &) {
              state.prefs.block_third_party_cookies =
                  !state.prefs.block_third_party_cookies;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_block_popups &) {
              state.prefs.block_popups = !state.prefs.block_popups;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_javascript &) {
              state.prefs.javascript_enabled = !state.prefs.javascript_enabled;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_webrtc_leak &) {
              state.prefs.webrtc_disable_non_proxied_udp =
                  !state.prefs.webrtc_disable_non_proxied_udp;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const open_primary_password_dialog &r) {
              if (state.ephemeral_mode) {
                state.privacy_feedback =
                    "Primary Password requires a persistent profile (disabled in --ephemeral mode).";
                return;
              }
              dismiss_overlays();
              state.vault_dialog_mode = std::clamp(r.mode, 0, 3);
              seed_dialog_draft(prefs_dialog::primary_password, false);
            },
            [&](const commit_primary_password &r) {
              if (state.ephemeral_mode || state.profile_dir.empty()) {
                state.vault_status_msg =
                    "Unavailable in ephemeral RAM-only mode.";
                return;
              }
              if (r.mode == 0) {
                // Set new Primary Password
                if (r.new_pw.size() < 4) {
                  state.vault_status_msg =
                      "Primary Password must be at least 4 characters.";
                  return;
                }
                if (r.new_pw != r.confirm_pw) {
                  state.vault_status_msg = "Passwords do not match.";
                  return;
                }
                storage::vault::vault_payload payload{
                    .profile_key_hex = state.vault_profile_key_hex};
                if (!storage::vault::save(state.profile_dir, r.new_pw,
                                          payload)) {
                  state.vault_status_msg = "Failed to write encrypted vault.pbenc.";
                  return;
                }
                state.vault_profile_key_hex = std::move(payload.profile_key_hex);
                state.vault_present = true;
                state.vault_unlocked = true;
                state.prefs.primary_password_enabled = true;
                state.vault_status_msg.clear();
                state.privacy_feedback =
                    "Primary Password set (vault.pbenc encrypted with PBKDF2-310k + ChaCha20-Poly1305).";
                sync_engine_policy();
                flush_profile();
                state.active_prefs_dialog = prefs_dialog::none;
                scene.clearFocus();
              } else if (r.mode == 1) {
                // Change Primary Password
                auto existing =
                    storage::vault::unlock(state.profile_dir, r.current_pw);
                if (!existing) {
                  state.vault_status_msg = "Current password is incorrect.";
                  return;
                }
                if (r.new_pw.size() < 4) {
                  state.vault_status_msg =
                      "New Primary Password must be at least 4 characters.";
                  return;
                }
                if (r.new_pw != r.confirm_pw) {
                  state.vault_status_msg = "New passwords do not match.";
                  return;
                }
                if (!storage::vault::save(state.profile_dir, r.new_pw,
                                          *existing)) {
                  state.vault_status_msg = "Failed to re-encrypt vault.pbenc.";
                  return;
                }
                state.vault_profile_key_hex = std::move(existing->profile_key_hex);
                state.vault_unlocked = true;
                state.vault_status_msg.clear();
                state.privacy_feedback =
                    "Primary Password changed (256-bit profile key preserved).";
                sync_engine_policy();
                flush_profile();
                state.active_prefs_dialog = prefs_dialog::none;
                scene.clearFocus();
              } else if (r.mode == 2) {
                // Remove Primary Password
                auto existing =
                    storage::vault::unlock(state.profile_dir, r.current_pw);
                if (!existing) {
                  state.vault_status_msg = "Current password is incorrect.";
                  return;
                }
                storage::vault::secure_zero_str(existing->profile_key_hex);
                storage::vault::secure_zero_str(state.vault_profile_key_hex);
                storage::vault::remove(state.profile_dir);
                state.vault_present = false;
                state.vault_unlocked = false;
                state.prefs.primary_password_enabled = false;
                state.vault_status_msg.clear();
                state.privacy_feedback =
                    "Primary Password removed and vault.pbenc deleted.";
                sync_engine_policy();
                flush_profile();
                state.active_prefs_dialog = prefs_dialog::none;
                scene.clearFocus();
              } else if (r.mode == 3) {
                // Unlock existing vault
                auto existing =
                    storage::vault::unlock(state.profile_dir, r.current_pw);
                if (!existing) {
                  state.vault_status_msg = "Incorrect Primary Password.";
                  return;
                }
                state.vault_profile_key_hex = std::move(existing->profile_key_hex);
                state.vault_unlocked = true;
                storage::load_profile(state.profile_dir, state);
                state.vault_status_msg.clear();
                state.privacy_feedback =
                    "Local vault unlocked & AEAD-encrypted profile decrypted.";
                sync_engine_policy();
                state.active_prefs_dialog = prefs_dialog::none;
                scene.clearFocus();
              }
            },
            [&](const lock_vault &) {
              storage::vault::secure_zero_str(state.vault_profile_key_hex);
              state.vault_unlocked = false;
              state.privacy_feedback =
                  "Local vault locked (profile key zeroed in RAM).";
            },
            [&](const toggle_pref_isolate_nss &) {
              state.prefs.isolate_nss_certdb = !state.prefs.isolate_nss_certdb;
              refresh_nss_path();
              sync_engine_policy();
              state.privacy_feedback =
                  state.prefs.isolate_nss_certdb
                      ? "Profile-local NSS cert store enabled (takes full effect on restart)."
                      : "Host shared ~/.pki/nssdb enabled (takes effect on restart).";
              mark_dirty();
            },
            [&](const toggle_pref_fp_rfp &) {
              state.prefs.fp_resist_fingerprinting =
                  !state.prefs.fp_resist_fingerprinting;
              sync_engine_policy();
              state.privacy_feedback =
                  state.prefs.fp_resist_fingerprinting
                      ? "Cromite / RFP anti-fingerprinting enabled (engine switches apply on restart)."
                      : "Cromite / RFP anti-fingerprinting disabled (restart to apply).";
              mark_dirty();
            },
            [&](const toggle_pref_fp_canvas &) {
              state.prefs.fp_canvas_noise = !state.prefs.fp_canvas_noise;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_fp_webgl &) {
              state.prefs.fp_webgl_mask = !state.prefs.fp_webgl_mask;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_fp_audio &) {
              state.prefs.fp_audio_noise = !state.prefs.fp_audio_noise;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_fp_hardware &) {
              state.prefs.fp_cap_hardware = !state.prefs.fp_cap_hardware;
              sync_engine_policy();
              mark_dirty();
            },
            [&](const toggle_pref_fp_timezone &) {
              state.prefs.fp_spoof_timezone_utc =
                  !state.prefs.fp_spoof_timezone_utc;
              sync_engine_policy();
              state.privacy_feedback =
                  state.prefs.fp_spoof_timezone_utc
                      ? "UTC timezone spoofing (TZ=UTC) enabled — restart to apply."
                      : "Host timezone restored — restart to apply.";
              mark_dirty();
            },
            [&](const toggle_pref_fp_letterboxing &) {
              state.prefs.fp_letterboxing = !state.prefs.fp_letterboxing;
              state.privacy_feedback =
                  state.prefs.fp_letterboxing
                      ? "Viewport letterboxing (200x100 quantization) enabled."
                      : "Viewport letterboxing disabled.";
              mark_dirty();
            },
            [&](const toggle_pref_net_guard &r) {
              switch (r.which) {
              case 0:
                state.prefs.block_local_network_access =
                    !state.prefs.block_local_network_access;
                state.privacy_feedback =
                    state.prefs.block_local_network_access
                        ? "Public -> localhost/LAN access blocking enabled."
                        : "Public -> localhost/LAN access blocking disabled.";
                break;
              case 1:
                state.prefs.block_speculation_prefetch =
                    !state.prefs.block_speculation_prefetch;
                state.privacy_feedback =
                    state.prefs.block_speculation_prefetch
                        ? "Speculation Rules, Prefetch & NEL blocking enabled."
                        : "Speculation Rules & Prefetch allowed (restart for Blink flag).";
                break;
              case 2:
                state.prefs.harden_tls_hsts_altsvc =
                    !state.prefs.harden_tls_hsts_altsvc;
                state.privacy_feedback =
                    state.prefs.harden_tls_hsts_altsvc
                        ? "TLS resumption, HSTS persistence & Alt-Svc hardened."
                        : "TLS/HSTS/Alt-Svc hardening relaxed (restart for net flags).";
                break;
              case 3:
                state.prefs.proxy_fail_closed = !state.prefs.proxy_fail_closed;
                state.privacy_feedback =
                    state.prefs.proxy_fail_closed
                        ? "Proxy fail-closed (no UDP/QUIC leak) enabled."
                        : "Proxy fail-closed disabled.";
                break;
              case 4:
                state.prefs.strip_tracking_params =
                    !state.prefs.strip_tracking_params;
                state.privacy_feedback =
                    state.prefs.strip_tracking_params
                        ? "Tracking query-parameter stripping enabled."
                        : "Tracking query-parameter stripping disabled.";
                break;
              case 5:
                state.prefs.block_bounce_tracking =
                    !state.prefs.block_bounce_tracking;
                state.privacy_feedback =
                    state.prefs.block_bounce_tracking
                        ? "Bounce-tracking cookie clearing enabled."
                        : "Bounce-tracking protection disabled.";
                break;
              case 6:
                state.prefs.sqlite_secure_delete =
                    !state.prefs.sqlite_secure_delete;
                state.privacy_feedback =
                    state.prefs.sqlite_secure_delete
                        ? "SQLite PRAGMA secure_delete=ON + WAL truncate enabled."
                        : "SQLite secure_delete relaxed (restart for engine SQL flag).";
                break;
              case 7:
                state.prefs.block_service_workers =
                    !state.prefs.block_service_workers;
                state.privacy_feedback =
                    state.prefs.block_service_workers
                        ? "Service Workers & background persistence blocked (restart for Blink flag)."
                        : "Service Workers allowed (restart for Blink flag).";
                break;
              case 8:
                state.prefs.jit_default_disabled =
                    !state.prefs.jit_default_disabled;
                state.privacy_feedback =
                    state.prefs.jit_default_disabled
                        ? "Default-jitless V8 mode enabled (only allowlisted sites get JIT/WASM)."
                        : "Default V8 JIT mode restored.";
                break;
              case 9:
                state.prefs.webgl_default_disabled =
                    !state.prefs.webgl_default_disabled;
                state.privacy_feedback =
                    state.prefs.webgl_default_disabled
                        ? "Default-deny WebGL1/2 enabled (only allowlisted sites get WebGL)."
                        : "Default WebGL mode restored.";
                break;
              case 10:
                state.prefs.matrix_firewall_enabled =
                    !state.prefs.matrix_firewall_enabled;
                state.privacy_feedback =
                    state.prefs.matrix_firewall_enabled
                        ? "Built-in 1st/3rd-party matrix firewall enabled."
                        : "Built-in matrix firewall disabled.";
                break;
              case 11:
                state.prefs.matrix_block_mask ^= (1u << 0);
                state.privacy_feedback =
                    (state.prefs.matrix_block_mask & (1u << 0))
                        ? "Matrix firewall: 3rd-party scripts BLOCKED."
                        : "Matrix firewall: 3rd-party scripts ALLOWED.";
                break;
              case 12:
                state.prefs.matrix_block_mask ^= (1u << 1);
                state.privacy_feedback =
                    (state.prefs.matrix_block_mask & (1u << 1))
                        ? "Matrix firewall: 3rd-party subframes BLOCKED."
                        : "Matrix firewall: 3rd-party subframes ALLOWED.";
                break;
              case 13:
                state.prefs.matrix_block_mask ^= (1u << 2);
                state.privacy_feedback =
                    (state.prefs.matrix_block_mask & (1u << 2))
                        ? "Matrix firewall: 3rd-party XHR/fetch BLOCKED."
                        : "Matrix firewall: 3rd-party XHR/fetch ALLOWED.";
                break;
              case 14:
                state.prefs.matrix_block_mask ^= (1u << 4);
                state.privacy_feedback =
                    (state.prefs.matrix_block_mask & (1u << 4))
                        ? "Matrix firewall: 3rd-party webfonts BLOCKED."
                        : "Matrix firewall: 3rd-party webfonts ALLOWED.";
                break;
              case 15:
                state.prefs.freeze_background_tabs =
                    !state.prefs.freeze_background_tabs;
                state.privacy_feedback =
                    state.prefs.freeze_background_tabs
                        ? "Aggressive background tab freezing enabled (30s idle)."
                        : "Background tab freezing disabled.";
                break;
              case 16:
                state.prefs.block_compression_dict =
                    !state.prefs.block_compression_dict;
                state.privacy_feedback =
                    state.prefs.block_compression_dict
                        ? "Compression Dictionary Transport headers stripped."
                        : "Compression Dictionary headers allowed.";
                break;
              case 17:
                state.prefs.strip_auth_on_redirect =
                    !state.prefs.strip_auth_on_redirect;
                state.privacy_feedback =
                    state.prefs.strip_auth_on_redirect
                        ? "Authorization stripped on cross-origin redirects."
                        : "Cross-origin redirect Authorization stripping disabled.";
                break;
              case 18:
                state.prefs.block_csp_reports = !state.prefs.block_csp_reports;
                state.privacy_feedback =
                    state.prefs.block_csp_reports
                        ? "Out-of-band CSP violation reports blocked."
                        : "CSP violation reports allowed (restart for Blink flag).";
                break;
              case 19:
                state.prefs.block_origin_trials =
                    !state.prefs.block_origin_trials;
                state.privacy_feedback =
                    state.prefs.block_origin_trials
                        ? "Origin-Trial tokens & X-Client-Data blocked."
                        : "Origin-Trial tokens allowed (restart for Blink flag).";
                break;
              case 20:
                state.prefs.block_external_protocols =
                    !state.prefs.block_external_protocols;
                state.privacy_feedback =
                    state.prefs.block_external_protocols
                        ? "External OS protocol handlers blocked by default."
                        : "External OS protocol handlers allowed.";
                break;
              case 21:
                state.prefs.block_mixed_content =
                    !state.prefs.block_mixed_content;
                state.privacy_feedback =
                    state.prefs.block_mixed_content
                        ? "Passive HTTP mixed content blocked on HTTPS pages."
                        : "Passive HTTP mixed content allowed.";
                break;
              case 22:
                state.prefs.offline_mode = !state.prefs.offline_mode;
                state.privacy_feedback =
                    state.prefs.offline_mode
                        ? "Strict Offline Mode ENABLED (all network traffic blocked)."
                        : "Offline Mode disabled (network active).";
                break;
              case 23:
                state.prefs.container_auto_purge =
                    !state.prefs.container_auto_purge;
                state.privacy_feedback =
                    state.prefs.container_auto_purge
                        ? "Container auto-purge enabled (clears cookies when last tab closes)."
                        : "Container auto-purge disabled.";
                break;
              case 24:
                state.prefs.force_nosniff = !state.prefs.force_nosniff;
                state.privacy_feedback =
                    state.prefs.force_nosniff
                        ? "Forced X-Content-Type-Options: nosniff enabled."
                        : "Forced nosniff disabled.";
                break;
              case 25:
                state.prefs.webrtc_hard_disable =
                    !state.prefs.webrtc_hard_disable;
                state.privacy_feedback =
                    state.prefs.webrtc_hard_disable
                        ? "WebRTC hard kill-switch ENABLED (restart for Blink flag)."
                        : "WebRTC enabled (non-proxied UDP guard remains active).";
                break;
              case 26:
                state.prefs.disable_ipv6 = !state.prefs.disable_ipv6;
                state.privacy_feedback =
                    state.prefs.disable_ipv6
                        ? "Strict IPv4-only mode enabled (prevents IPv6 VPN leaks)."
                        : "Dual-stack IPv4/IPv6 enabled.";
                break;
              case 27:
                state.prefs.block_dns_rebinding =
                    !state.prefs.block_dns_rebinding;
                state.privacy_feedback =
                    state.prefs.block_dns_rebinding
                        ? "Socket-level DNS Rebinding protection enabled."
                        : "DNS Rebinding protection disabled.";
                break;
              case 28:
                state.prefs.block_storage_access_api =
                    !state.prefs.block_storage_access_api;
                state.privacy_feedback =
                    state.prefs.block_storage_access_api
                        ? "Storage Access API (requestStorageAccess) blocked."
                        : "Storage Access API allowed (restart for Blink flag).";
                break;
              case 29:
                state.prefs.block_clipboard_read =
                    !state.prefs.block_clipboard_read;
                state.privacy_feedback =
                    state.prefs.block_clipboard_read
                        ? "Async Clipboard read/readText blocked by default."
                        : "Async Clipboard read allowed (restart for Blink flag).";
                break;
              case 30:
                state.prefs.strip_3p_etag = !state.prefs.strip_3p_etag;
                state.privacy_feedback =
                    state.prefs.strip_3p_etag
                        ? "Third-party ETag / If-None-Match supercookies stripped."
                        : "Third-party ETag headers allowed.";
                break;
              case 31:
                state.prefs.enforce_coop_same_origin =
                    !state.prefs.enforce_coop_same_origin;
                state.privacy_feedback =
                    state.prefs.enforce_coop_same_origin
                        ? "Strict Cross-Origin-Opener-Policy: same-origin enabled."
                        : "Default Cross-Origin-Opener-Policy restored.";
                break;
              case 32:
                state.prefs.block_url_credentials =
                    !state.prefs.block_url_credentials;
                state.privacy_feedback =
                    state.prefs.block_url_credentials
                        ? "Embedded user:pass@host phishing URLs blocked."
                        : "Embedded URL credentials allowed.";
                break;
              case 33:
                state.prefs.tls_min_1_3 = !state.prefs.tls_min_1_3;
                state.privacy_feedback =
                    state.prefs.tls_min_1_3
                        ? "Strict TLS 1.3-only mode enabled (TLS 1.2 rejected)."
                        : "TLS 1.2+ compatibility mode restored.";
                break;
              case 34:
                state.prefs.cookie_max_days =
                    (state.prefs.cookie_max_days == 0)   ? 1
                    : (state.prefs.cookie_max_days == 1) ? 7
                    : (state.prefs.cookie_max_days == 7) ? 30
                    : (state.prefs.cookie_max_days == 30) ? 400
                                                          : 0;
                state.privacy_feedback =
                    state.prefs.cookie_max_days == 0
                        ? "Cookie TTL cap: session-only (0 days; restart for engine)."
                        : ("Cookie TTL cap: " +
                           std::to_string(state.prefs.cookie_max_days) +
                           " days (restart for engine).");
                break;
              case 35:
                state.prefs.disable_shared_array_buffer =
                    !state.prefs.disable_shared_array_buffer;
                state.privacy_feedback =
                    state.prefs.disable_shared_array_buffer
                        ? "SharedArrayBuffer blocked even under COOP/COEP."
                        : "SharedArrayBuffer allowed under COOP/COEP.";
                break;
              case 36:
                state.prefs.disable_wasm_simd_gc =
                    !state.prefs.disable_wasm_simd_gc;
                state.privacy_feedback =
                    state.prefs.disable_wasm_simd_gc
                        ? "WASM SIMD & GC extensions disabled (--no-wasm-simd --no-wasm-gc)."
                        : "WASM SIMD & GC extensions enabled.";
                break;
              case 37:
                state.prefs.disable_media_preload =
                    !state.prefs.disable_media_preload;
                state.privacy_feedback =
                    state.prefs.disable_media_preload
                        ? "Background HTML media preload=auto blocked (preload=none)."
                        : "HTML media preload allowed.";
                break;
              case 38:
                state.prefs.block_mixed_forms = !state.prefs.block_mixed_forms;
                state.privacy_feedback =
                    state.prefs.block_mixed_forms
                        ? "HTTPS->HTTP mixed-content form submissions hard-blocked."
                        : "Mixed-content form submissions allowed.";
                break;
              case 39:
                state.prefs.mask_os_window_title =
                    !state.prefs.mask_os_window_title;
                state.privacy_feedback =
                    state.prefs.mask_os_window_title
                        ? "OS window title masked (hides active tab title from X11/Wayland)."
                        : "OS window title shows active tab title.";
                break;
              case 40:
                state.prefs.v8_max_heap_mb =
                    (state.prefs.v8_max_heap_mb == 512)    ? 1024
                    : (state.prefs.v8_max_heap_mb == 1024) ? 2048
                    : (state.prefs.v8_max_heap_mb == 2048) ? 0
                                                           : 512;
                state.privacy_feedback =
                    state.prefs.v8_max_heap_mb == 0
                        ? "V8 heap ceiling: unbounded (restart for engine)."
                        : ("V8 heap ceiling: " +
                           std::to_string(state.prefs.v8_max_heap_mb) +
                           " MiB (restart for engine).");
                break;
              case 41:
                state.prefs.disallow_cross_site_referrer_relax =
                    !state.prefs.disallow_cross_site_referrer_relax;
                state.privacy_feedback =
                    state.prefs.disallow_cross_site_referrer_relax
                        ? "Cross-site Referrer-Policy relaxation (unsafe-url) clamped."
                        : "Site Referrer-Policy overrides allowed.";
                break;
              case 42:
                state.prefs.disable_disk_code_cache =
                    !state.prefs.disable_disk_code_cache;
                state.privacy_feedback =
                    state.prefs.disable_disk_code_cache
                        ? "Disk V8 Code Cache & GPU shader cache disabled."
                        : "Disk V8 Code Cache enabled (restart for engine).";
                break;
              case 43:
                state.prefs.storage_quota_cap_mb =
                    (state.prefs.storage_quota_cap_mb == 256)    ? 512
                    : (state.prefs.storage_quota_cap_mb == 512)  ? 1024
                    : (state.prefs.storage_quota_cap_mb == 1024) ? 0
                                                                 : 256;
                state.privacy_feedback =
                    state.prefs.storage_quota_cap_mb == 0
                        ? "Web storage quota cap: unbounded (restart for engine)."
                        : ("Web storage quota cap: " +
                           std::to_string(state.prefs.storage_quota_cap_mb) +
                           " MiB (restart for engine).");
                break;
              case 44:
                state.prefs.disable_media_capture_stream =
                    !state.prefs.disable_media_capture_stream;
                state.privacy_feedback =
                    state.prefs.disable_media_capture_stream
                        ? "MediaRecorder & canvas.captureStream gated (restart)."
                        : "MediaRecorder & canvas.captureStream allowed (restart).";
                break;
              case 45:
                state.prefs.disable_pointer_lock =
                    !state.prefs.disable_pointer_lock;
                state.privacy_feedback =
                    state.prefs.disable_pointer_lock
                        ? "Pointer Lock API blocked by default (restart)."
                        : "Pointer Lock API allowed (restart).";
                break;
              case 46:
                state.prefs.block_back_hijack_beforeunload =
                    !state.prefs.block_back_hijack_beforeunload;
                state.privacy_feedback =
                    state.prefs.block_back_hijack_beforeunload
                        ? "Back-button pushState hijack & beforeunload traps blocked."
                        : "Standard pushState / beforeunload behavior restored.";
                break;
              case 47:
                state.prefs.force_allow_paste = !state.prefs.force_allow_paste;
                state.privacy_feedback =
                    state.prefs.force_allow_paste
                        ? "Sites blocked from cancelling Ctrl+V / password-manager paste."
                        : "Sites allowed to cancel paste events.";
                break;
              case 48:
                state.prefs.force_context_menu = !state.prefs.force_context_menu;
                state.privacy_feedback =
                    state.prefs.force_context_menu
                        ? "Browser right-click context menu forced over site JS."
                        : "Site custom context menus allowed.";
                break;
              case 49:
                state.prefs.remote_fonts_mode =
                    (state.prefs.remote_fonts_mode + 1) % 3;
                state.privacy_feedback =
                    state.prefs.remote_fonts_mode == 0
                        ? "Remote WebFonts: allow all."
                        : (state.prefs.remote_fonts_mode == 1
                               ? "Remote WebFonts: first-party only (3P blocked)."
                               : "Remote WebFonts: block all downloadable fonts.");
                break;
              case 50:
                state.prefs.inject_upgrade_insecure_requests =
                    !state.prefs.inject_upgrade_insecure_requests;
                state.privacy_feedback =
                    state.prefs.inject_upgrade_insecure_requests
                        ? "Upgrade-Insecure-Requests: 1 header enabled."
                        : "Upgrade-Insecure-Requests header disabled.";
                break;
              case 51:
                state.prefs.inject_baseline_csp = !state.prefs.inject_baseline_csp;
                state.privacy_feedback =
                    state.prefs.inject_baseline_csp
                        ? "Defensive baseline CSP injected when server omits CSP."
                        : "Baseline CSP injection disabled.";
                break;
              case 52:
                state.prefs.strip_http_link_preload =
                    !state.prefs.strip_http_link_preload;
                state.privacy_feedback =
                    state.prefs.strip_http_link_preload
                        ? "HTTP Link: speculative preconnect/preload headers stripped."
                        : "HTTP Link: preload headers allowed.";
                break;
              case 53:
                state.prefs.disable_ws_deflate = !state.prefs.disable_ws_deflate;
                state.privacy_feedback =
                    state.prefs.disable_ws_deflate
                        ? "WebSocket permessage-deflate disabled (CRIME/BREACH defense)."
                        : "WebSocket permessage-deflate allowed (restart for engine).";
                break;
              case 54:
                state.prefs.strip_pac_url_path = !state.prefs.strip_pac_url_path;
                state.privacy_feedback =
                    state.prefs.strip_pac_url_path
                        ? "Proxy PAC URLs stripped to origin-only (path/query hidden)."
                        : "Full HTTP URLs exposed to Proxy PAC scripts.";
                break;
              case 55:
                state.prefs.spoof_navigator_online =
                    !state.prefs.spoof_navigator_online;
                state.privacy_feedback =
                    state.prefs.spoof_navigator_online
                        ? "navigator.onLine spoofed to constant true (Tor/Mullvad parity)."
                        : "navigator.onLine exposes live interface state.";
                break;
              case 56:
                state.prefs.disable_eme = !state.prefs.disable_eme;
                state.privacy_feedback =
                    state.prefs.disable_eme
                        ? "Encrypted Media Extensions (EME) blocked by default."
                        : "EME probing allowed (restart for engine).";
                break;
              case 57:
                state.prefs.disable_cookie_store =
                    !state.prefs.disable_cookie_store;
                state.privacy_feedback =
                    state.prefs.disable_cookie_store
                        ? "Async CookieStore API disabled by default."
                        : "Async CookieStore API allowed (restart for engine).";
                break;
              case 58:
                state.prefs.disable_cross_tab_sync =
                    !state.prefs.disable_cross_tab_sync;
                state.privacy_feedback =
                    state.prefs.disable_cross_tab_sync
                        ? "BroadcastChannel & Web Locks blocked across tabs (restart)."
                        : "BroadcastChannel & Web Locks allowed.";
                break;
              case 59:
                state.prefs.disable_fullscreen_api =
                    !state.prefs.disable_fullscreen_api;
                state.privacy_feedback =
                    state.prefs.disable_fullscreen_api
                        ? "Fullscreen API hard-blocked (defeats fullscreen UI spoofing)."
                        : "Fullscreen API allowed.";
                break;
              case 60:
                state.prefs.disable_video_pip = !state.prefs.disable_video_pip;
                state.privacy_feedback =
                    state.prefs.disable_video_pip
                        ? "Classic Video Picture-in-Picture blocked by default."
                        : "Video Picture-in-Picture allowed (restart for engine).";
                break;
              default:
                break;
              }
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_container_proxy &r) {
              if (r.container == "personal")
                state.prefs.container_proxy_personal = r.rule;
              else if (r.container == "work")
                state.prefs.container_proxy_work = r.rule;
              else if (r.container == "banking")
                state.prefs.container_proxy_banking = r.rule;
              else if (r.container == "shopping")
                state.prefs.container_proxy_shopping = r.rule;
              sync_engine_policy();
              state.privacy_feedback =
                  "Container '" + r.container + "' proxy: " +
                  (r.rule.empty() ? "(inherit global)" : r.rule);
              mark_dirty();
            },
            [&](const cycle_permission &r) {
              const auto next_ask_block_allow = [](int cur) {
                if (cur == 3) return 2; // Ask -> Block
                if (cur == 2) return 1; // Block -> Allow
                return 3;               // Allow -> Ask
              };
              switch (r.which) {
              case 0:
                state.prefs.perm_geolocation =
                    next_ask_block_allow(state.prefs.perm_geolocation);
                break;
              case 1:
                state.prefs.perm_camera =
                    next_ask_block_allow(state.prefs.perm_camera);
                break;
              case 2:
                state.prefs.perm_microphone =
                    next_ask_block_allow(state.prefs.perm_microphone);
                break;
              case 3:
                state.prefs.perm_notifications =
                    next_ask_block_allow(state.prefs.perm_notifications);
                break;
              case 4:
                state.prefs.perm_autoplay =
                    (state.prefs.perm_autoplay + 1) % 3;
                break;
              case 5:
                state.prefs.perm_clipboard =
                    next_ask_block_allow(state.prefs.perm_clipboard);
                break;
              default:
                break;
              }
              sync_engine_policy();
              mark_dirty();
            },
            [&](const set_config_filter &r) { state.config_filter = r.query; },
            [&](const save_profile_now &) { flush_profile(); },
            [&](const clear_history &) {
              state.history_log.clear();
              if (!state.ephemeral_mode && !state.profile_dir.empty()) {
                storage::secure_wipe_file(
                    std::filesystem::path(state.profile_dir) / "history.json");
              }
              state.privacy_feedback = "Browsing history securely wiped";
              flush_profile();
            },
            [&](const clear_cookies &r) {
              engine.clear_cookies(r.container);
              state.privacy_feedback =
                  r.container == "all"
                      ? "All cookies cleared across Chromium contexts"
                      : ("Cookies cleared for container: " + r.container);
            },
            [&](const clear_all_site_data &) {
              state.history_log.clear();
              if (!state.ephemeral_mode && !state.profile_dir.empty()) {
                storage::secure_wipe_file(
                    std::filesystem::path(state.profile_dir) / "history.json");
              }
              engine.clear_cookies("all");
              engine.clear_cache();
              state.privacy_feedback =
                  "History securely wiped, cookies & cache cleared";
              flush_profile();
            },
            [&](const new_identity &) {
              dismiss_overlays();
              for (const auto &t : state.tabs)
                engine.close_tab(t.id);
              state.tabs.clear();
              state.recently_closed.clear();
              state.history_log.clear();
              state.prefs.reader_mode = false;
              if (!state.ephemeral_mode && !state.profile_dir.empty()) {
                storage::secure_wipe_file(
                    std::filesystem::path(state.profile_dir) / "history.json");
              }
              engine.clear_cookies("all");
              engine.clear_cache();
              engine.rotate_fingerprint_seed();
              sync_engine_policy();
              tab fresh{
                  .id = {state.next_tab_id++},
                  .title = "New Tab",
                  .url = "about:newtab",
                  .history = {"about:newtab"},
                  .history_index = 0,
                  .pinned = false,
                  .loading = false,
                  .container = tab_container::none,
              };
              state.active_tab = fresh.id;
              state.tabs.push_back(std::move(fresh));
              state.privacy_feedback =
                  "New Identity ready: session wiped & fingerprint seed rotated";
              flush_profile();
            },
            [&](const toggle_reader_mode &) {
              state.prefs.reader_mode = !state.prefs.reader_mode;
              sync_engine_policy();
              if (tab *t = state.current_tab();
                  t && !is_internal_page(t->url)) {
                engine.reload(t->id);
              }
              state.privacy_feedback =
                  state.prefs.reader_mode
                      ? "Reader Mode enabled (distraction-free layout)"
                      : "Reader Mode disabled";
              mark_dirty();
            },
            [&](const view_page_source &) {
              dismiss_overlays();
              if (const tab *cur = state.current_tab();
                  cur && !cur->url.empty() && !is_internal_page(cur->url) &&
                  !cur->url.starts_with("view-source:")) {
                const std::string src_url = "view-source:" + cur->url;
                tab fresh{
                    .id = {state.next_tab_id++},
                    .title = "Source: " + cur->title,
                    .url = src_url,
                    .history = {src_url},
                    .history_index = 0,
                    .pinned = false,
                    .loading = true,
                    .container = cur->container,
                };
                const tab_id new_id = fresh.id;
                const tab_container cont = fresh.container;
                state.active_tab = new_id;
                state.tabs.push_back(std::move(fresh));
                engine.ensure_tab(new_id, src_url,
                                  static_cast<int>(initial_width),
                                  std::max(200, static_cast<int>(initial_height) - 113),
                                  cont);
                mark_dirty();
              }
            },
            [&](const cycle_librejs_mode &) {
              state.prefs.librejs_mode = (state.prefs.librejs_mode + 1) % 3;
              sync_engine_policy();
              state.privacy_feedback =
                  std::string("GNU LibreJS mode: ") +
                  std::string(librejs_mode_name(state.prefs.librejs_mode));
              mark_dirty();
            },
            [&](const apply_privacy_preset &r) {
              const int p = std::clamp(r.preset, 0, 3);
              state.prefs.security_preset = p;
              if (p == 0) {
                state.prefs.tracking_protection = 1;
                state.prefs.block_tracking_content = true;
                state.prefs.block_third_party_cookies = true;
                state.prefs.https_only = true;
                state.prefs.send_gpc = true;
                state.prefs.javascript_enabled = true;
                state.prefs.fp_resist_fingerprinting = true;
                state.prefs.fp_letterboxing = false;
                state.prefs.jit_default_disabled = false;
                state.prefs.disable_wasm_simd_gc = false;
                state.prefs.remote_fonts_mode = 1;
                state.prefs.librejs_mode = 1;
                state.prefs.container_auto_purge = false;
              } else if (p == 1) {
                state.prefs.tracking_protection = 2;
                state.prefs.block_tracking_content = true;
                state.prefs.block_third_party_cookies = true;
                state.prefs.block_bounce_tracking = true;
                state.prefs.strip_tracking_params = true;
                state.prefs.https_only = true;
                state.prefs.send_gpc = true;
                state.prefs.trim_referer = 2;
                state.prefs.javascript_enabled = true;
                state.prefs.fp_resist_fingerprinting = true;
                state.prefs.fp_letterboxing = true;
                state.prefs.block_local_network_access = true;
                state.prefs.container_auto_purge = true;
                state.prefs.remote_fonts_mode = 1;
                state.prefs.librejs_mode = 1;
                state.prefs.ephemeral_engine_cache = true;
              } else if (p == 2) {
                state.prefs.tracking_protection = 2;
                state.prefs.block_tracking_content = true;
                state.prefs.block_third_party_cookies = true;
                state.prefs.block_bounce_tracking = true;
                state.prefs.strip_tracking_params = true;
                state.prefs.https_only = true;
                state.prefs.send_gpc = true;
                state.prefs.trim_referer = 2;
                state.prefs.javascript_enabled = true;
                state.prefs.fp_resist_fingerprinting = true;
                state.prefs.fp_letterboxing = true;
                state.prefs.jit_default_disabled = true;
                state.prefs.disable_wasm_simd_gc = true;
                state.prefs.remote_fonts_mode = 2;
                state.prefs.block_local_network_access = true;
                state.prefs.container_auto_purge = true;
                state.prefs.clear_cookies_on_close = true;
                state.prefs.clear_history_on_close = true;
                state.prefs.ephemeral_engine_cache = true;
                state.prefs.librejs_mode = 2;
                state.prefs.cookie_max_days = 1;
              } else {
                state.prefs.tracking_protection = 2;
                state.prefs.block_tracking_content = true;
                state.prefs.block_third_party_cookies = true;
                state.prefs.block_bounce_tracking = true;
                state.prefs.strip_tracking_params = true;
                state.prefs.https_only = true;
                state.prefs.send_gpc = true;
                state.prefs.trim_referer = 2;
                state.prefs.javascript_enabled = false;
                state.prefs.fp_resist_fingerprinting = true;
                state.prefs.fp_letterboxing = true;
                state.prefs.jit_default_disabled = true;
                state.prefs.disable_wasm_simd_gc = true;
                state.prefs.remote_fonts_mode = 2;
                state.prefs.block_local_network_access = true;
                state.prefs.container_auto_purge = true;
                state.prefs.clear_cookies_on_close = true;
                state.prefs.clear_history_on_close = true;
                state.prefs.ephemeral_engine_cache = true;
                state.prefs.librejs_mode = 2;
                state.prefs.matrix_firewall_enabled = true;
                state.prefs.matrix_block_mask = 0xFFu;
                state.prefs.cookie_max_days = 1;
              }
              sync_engine_policy();
              state.privacy_feedback =
                  std::string("Applied privacy preset: ") +
                  std::string(security_preset_name(p));
              mark_dirty();
            },
            [&](const open_about_privacy &) {
              dismiss_overlays();
              open_or_focus_internal("about:privacy", "Privacy Dashboard");
            },
            [&](const open_about_certificate &) {
              dismiss_overlays();
              open_or_focus_internal("about:certificate",
                                     "TLS Certificate Inspector");
            },
            [&](const toggle_page_actions &) {
              const bool next = !state.page_actions_open;
              dismiss_overlays();
              state.page_actions_open = next;
            },
            [&](const request_close_multiple_tabs &r) {
              dismiss_overlays();
              state.confirm_close_tabs_open = true;
              state.confirm_close_kind = r.kind;
              state.confirm_close_keep_id = r.keep_id;
            },
            [&](const confirm_close_tabs_ok &) {
              const int kind = state.confirm_close_kind;
              const tab_id keep = state.confirm_close_keep_id;
              state.confirm_close_tabs_open = false;
              if (kind == 0) {
                flush_profile();
                pb_window_request_close();
              } else {
                for (const auto &t : state.tabs) {
                  if (t.id != keep && !t.pinned) {
                    engine.close_tab(t.id);
                    state.recently_closed.push_back(t);
                  }
                }
                while (state.recently_closed.size() > 16)
                  state.recently_closed.erase(state.recently_closed.begin());
                std::erase_if(state.tabs, [&](const tab &t) {
                  return t.id != keep && !t.pinned;
                });
                state.active_tab = keep;
                mark_dirty();
              }
            },
            [&](const confirm_close_tabs_cancel &) {
              state.confirm_close_tabs_open = false;
            },
            [&](const clean_copy_url &) {
              dismiss_overlays();
              if (const tab *cur = state.current_tab(); cur) {
                char cleaned[2048];
                pb_engine_policy clean_pol{};
                clean_pol.strip_tracking_params = 1;
                clean_pol.block_bounce_tracking = 1;
                int stripped = pb_net_clean_url(cur->url.c_str(), cleaned,
                                                sizeof(cleaned), &clean_pol);
                const char *out = (stripped > 0) ? cleaned : cur->url.c_str();
                pb_clipboard_set_text(out);
                state.privacy_feedback =
                    stripped > 0
                        ? ("Copied clean URL (" + std::to_string(stripped) +
                           " tracking params removed)")
                        : "Copied clean URL to clipboard";
              }
            },
            [&](const export_policy_json &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Export unavailable in ephemeral mode";
                return;
              }
              const auto src =
                  std::filesystem::path(state.profile_dir) / "prefs.json";
              const auto dst =
                  std::filesystem::path(state.profile_dir) / "pb_policy.json";
              flush_profile();
              std::error_code ec;
              std::filesystem::copy_file(
                  src, dst,
                  std::filesystem::copy_options::overwrite_existing, ec);
              state.policy_feedback =
                  ec ? ("Policy export failed: " + ec.message())
                     : ("Exported declarative policy to " + dst.string());
            },
            [&](const import_policy_json &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Import unavailable in ephemeral mode";
                return;
              }
              const auto src =
                  std::filesystem::path(state.profile_dir) / "pb_policy.json";
              const auto dst =
                  std::filesystem::path(state.profile_dir) / "prefs.json";
              std::error_code ec;
              if (!std::filesystem::exists(src, ec)) {
                state.policy_feedback =
                    "Place pb_policy.json in " + state.profile_dir + " first";
                return;
              }
              std::filesystem::copy_file(
                  src, dst,
                  std::filesystem::copy_options::overwrite_existing, ec);
              if (!ec) {
                storage::load_profile(state.profile_dir, state);
                sync_engine_policy();
                state.policy_feedback =
                    "Imported declarative policy from " + src.string();
              } else {
                state.policy_feedback = "Policy import failed: " + ec.message();
              }
            },
            [&](const export_bookmarks_html &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Export unavailable in ephemeral mode";
                return;
              }
              const auto dst =
                  std::filesystem::path(state.profile_dir) / "bookmarks.html";
              const bool ok =
                  storage::export_bookmarks_html(dst, state.bookmarks);
              state.policy_feedback =
                  ok ? ("Exported " + std::to_string(state.bookmarks.size()) +
                        " bookmarks to " + dst.string())
                     : "Failed to export bookmarks.html";
            },
            [&](const import_bookmarks_html &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Import unavailable in ephemeral mode";
                return;
              }
              const auto src =
                  std::filesystem::path(state.profile_dir) / "bookmarks.html";
              const int added =
                  storage::import_bookmarks_html(src, state.bookmarks);
              if (added < 0) {
                state.policy_feedback =
                    "Place Firefox/Netscape bookmarks.html in " +
                    state.profile_dir + " first";
              } else {
                mark_dirty();
                state.policy_feedback =
                    "Imported " + std::to_string(added) +
                    " new bookmarks from " + src.string();
              }
            },
            [&](const export_encrypted_backup &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Backup unavailable in ephemeral mode";
                return;
              }
              if (!state.vault_unlocked) {
                state.policy_feedback =
                    "Unlock Primary Password Vault in Settings -> Privacy first to export E2EE backup";
                return;
              }
              flush_profile();
              const bool ok =
                  storage::export_encrypted_backup(state.profile_dir, state);
              state.policy_feedback =
                  ok ? ("Exported ChaCha20-Poly1305 E2EE backup to " +
                        state.profile_dir + "/pb-backup.pbenc")
                     : "Encrypted backup export failed";
            },
            [&](const import_encrypted_backup &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback = "Restore unavailable in ephemeral mode";
                return;
              }
              if (!state.vault_unlocked) {
                state.policy_feedback =
                    "Unlock Primary Password Vault first to decrypt pb-backup.pbenc";
                return;
              }
              const int added =
                  storage::import_encrypted_backup(state.profile_dir, state);
              if (added < 0) {
                state.policy_feedback =
                    "Backup missing or Poly1305 tag/key verification failed for " +
                    state.profile_dir + "/pb-backup.pbenc";
              } else {
                sync_engine_policy();
                mark_dirty();
                state.policy_feedback =
                    "Authenticated & restored E2EE backup (+" +
                    std::to_string(added) + " new bookmarks, prefs synced)";
              }
            },
            [&](const clear_audit_log &) {
              engine.clear_audit_log();
              state.recent_blocks.clear();
              state.policy_feedback = "Cleared live privacy shield audit log";
            },
            [&](const toggle_tor_proxy &) {
              const bool is_tor =
                  (state.prefs.proxy_mode == 3 &&
                   state.prefs.proxy_socks_host == "127.0.0.1" &&
                   state.prefs.proxy_socks_port == 9050);
              if (is_tor) {
                state.prefs.proxy_mode = 0;
                state.prefs.proxy_server.clear();
                state.policy_feedback = "Tor SOCKS5h disabled (Direct routing)";
              } else {
                state.prefs.proxy_mode = 3;
                state.prefs.proxy_http_host.clear();
                state.prefs.proxy_http_port = 0;
                state.prefs.proxy_https_host.clear();
                state.prefs.proxy_https_port = 0;
                state.prefs.proxy_socks_host = "127.0.0.1";
                state.prefs.proxy_socks_port = 9050;
                state.prefs.proxy_socks_version = 5;
                state.prefs.proxy_socks_remote_dns = true;
                state.prefs.proxy_fail_closed = true;
                state.prefs.proxy_server = "socks5h://127.0.0.1:9050";
                state.policy_feedback =
                    "Tor SOCKS5h enabled (socks5h://127.0.0.1:9050, remote DNS, fail-closed)";
              }
              sync_engine_policy();
              mark_dirty();
            },
            [&](const reload_filter_lists &) {
              if (state.profile_dir.empty()) {
                state.policy_feedback =
                    "Custom filter lists require a persistent profile directory";
                return;
              }
              const auto fdir =
                  std::filesystem::path(state.profile_dir) / "filters";
              std::error_code ec;
              std::filesystem::create_directories(fdir, ec);
              const auto user_file = fdir / "user_filters.txt";
              if (!std::filesystem::exists(user_file, ec)) {
                std::ofstream out(user_file);
                if (out) {
                  out << "! Progressive Browser Native ABP/uBO/Hosts Filter List\n"
                      << "! Drop EasyList / EasyPrivacy / StevenBlack hosts *.txt files into this folder.\n"
                      << "! Examples:\n"
                      << "!   ||ads.example^\n"
                      << "!   0.0.0.0 tracker.example\n"
                      << "!   @@||allowed.example^\n";
                }
              }
              const int loaded = engine.reload_filters(fdir.string());
              state.loaded_filter_rules = loaded;
              state.policy_feedback =
                  "Loaded " + std::to_string(loaded) +
                  " custom ABP/hosts rules from " + fdir.string();
            },
            [&](const toggle_site_override &r) {
              if (r.host.empty())
                return;
              const char *label = "Site override";
              if (r.kind == 0) {
                state.prefs.jit_allowlist =
                    toggle_host_in_csv_list(state.prefs.jit_allowlist, r.host);
                label = host_in_csv_list(state.prefs.jit_allowlist, r.host)
                            ? "Allowed V8 JIT on "
                            : "Blocked V8 JIT on ";
              } else if (r.kind == 1) {
                state.prefs.webgl_allowlist =
                    toggle_host_in_csv_list(state.prefs.webgl_allowlist, r.host);
                label = host_in_csv_list(state.prefs.webgl_allowlist, r.host)
                            ? "Allowed WebGL on "
                            : "Blocked WebGL on ";
              } else if (r.kind == 2) {
                state.prefs.matrix_allowlist =
                    toggle_host_in_csv_list(state.prefs.matrix_allowlist, r.host);
                label = host_in_csv_list(state.prefs.matrix_allowlist, r.host)
                            ? "Trusted Matrix 3P on "
                            : "Filtered Matrix 3P on ";
              }
              sync_engine_policy();
              if (const tab *active = state.current_tab();
                  active && !is_internal_page(active->url)) {
                engine.reload(active->id);
              }
              state.privacy_feedback = std::string(label) + r.host;
              mark_dirty();
            },
            [&](const window_minimize &) { pb_window_minimize(); },
            [&](const window_maximize &) { pb_window_toggle_maximize(); },
            [&](const window_close &) {
              if (state.prefs.confirm_close_multiple_tabs &&
                  state.tabs.size() > 1) {
                dismiss_overlays();
                state.confirm_close_tabs_open = true;
                state.confirm_close_kind = 0;
                return;
              }
              flush_profile();
              pb_window_request_close();
            },
        },
        one);
  }

  void sync_engine_metadata() {
    if (!engine.is_live())
      return;
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::pair<std::string, tab_container>> pending_popups;
    state.active_cursor_type = 0;
    for (tab &one : state.tabs) {
      if (is_internal_page(one.url))
        continue;
      // Block 5 (#22): aggressive background tab visibility & page freezing.
      if (one.id == state.active_tab) {
        one.last_active_tp = now;
        if (one.bg_hidden || one.bg_frozen) {
          engine.set_background(one.id, false, false);
          one.bg_hidden = false;
          one.bg_frozen = false;
        }
      } else if (state.prefs.freeze_background_tabs) {
        const bool should_freeze =
            (now - one.last_active_tp) >= std::chrono::seconds(30);
        if (!one.bg_hidden || one.bg_frozen != should_freeze) {
          engine.set_background(one.id, true, should_freeze);
          one.bg_hidden = true;
          one.bg_frozen = should_freeze;
        }
        if (one.bg_frozen)
          continue; // skip readback polling on frozen background tabs
      } else if (one.bg_hidden || one.bg_frozen) {
        engine.set_background(one.id, false, false);
        one.bg_hidden = false;
        one.bg_frozen = false;
      }
      const auto snap = engine.poll(one.id);
      if (!snap)
        continue;
      const bool url_changed = !snap->url.empty() && snap->url != one.url;
      const bool title_changed = !snap->title.empty() && snap->title != one.title;
      if (!snap->title.empty())
        one.title = snap->title;
      if (!snap->url.empty()) {
        one.url = snap->url;
        one.secure =
            one.url.starts_with("https://") || one.url.starts_with("about:") ||
            one.url.starts_with("moz-extension://");
      }
      if (url_changed)
        record_history(one.title, one.url);
      if (url_changed || title_changed)
        mark_dirty();
      one.loading = snap->loading;
      one.engine_can_go_back = snap->can_go_back;
      one.engine_can_go_forward = snap->can_go_forward;
      one.blocked_trackers = snap->blocked_trackers;
      one.blocked_images = snap->blocked_images;
      one.blocked_popups = snap->blocked_popups;
      one.https_upgrades = snap->https_upgrades;
      one.blocked_local_requests = snap->blocked_local_requests;
      one.stripped_tracking_params = snap->stripped_tracking_params;
      one.librejs_free_scripts = snap->librejs_free_scripts;
      one.librejs_blocked_scripts = snap->librejs_blocked_scripts;
      if (!snap->tls_version.empty()) {
        one.tls_version = snap->tls_version;
        one.tls_cipher = snap->tls_cipher;
        one.tls_subject = snap->tls_subject;
        one.tls_issuer = snap->tls_issuer;
        one.tls_fingerprint = snap->tls_fingerprint;
      }
      if (snap->popup_rev != 0 && snap->popup_rev != one.last_popup_rev) {
        one.last_popup_rev = snap->popup_rev;
        if (!snap->popup_url.empty()) {
          if (state.prefs.open_links_in_tabs)
            pending_popups.emplace_back(snap->popup_url, one.container);
          else
            navigate_active(snap->popup_url);
        }
      }
      if (one.id == state.active_tab) {
        state.status_text = snap->status;
        state.active_cursor_type = snap->cursor_type;
        if (state.find.open) {
          state.find.total_matches = snap->find_count;
          state.find.current_match = snap->find_active;
        }
        if (snap->context_menu_rev != 0 &&
            snap->context_menu_rev != one.last_context_menu_rev) {
          one.last_context_menu_rev = snap->context_menu_rev;
          const auto &vp = scene.root().viewport_bounds();
          dismiss_overlays();
          state.context_menu = context_menu_state{
              .kind = context_menu_kind::page,
              .x = vp.left() + static_cast<float>(snap->ctx_x),
              .y = vp.top() + static_cast<float>(snap->ctx_y),
              .target_tab = one.id,
              .link_url = snap->ctx_link_url,
              .selection = snap->ctx_selection,
              .is_editable = snap->ctx_is_editable,
          };
        }
      }
    }
    for (const auto &[url, container] : pending_popups)
      apply_request(new_tab{url, container});

    const auto polled_dl = engine.poll_downloads();
    state.downloads.clear();
    state.downloads.reserve(polled_dl.size());
    for (const auto &d : polled_dl) {
      state.downloads.push_back(download_entry{
          .id = d.id,
          .percent = d.percent,
          .in_progress = d.in_progress,
          .complete = d.complete,
          .canceled = d.canceled,
          .received_bytes = d.received_bytes,
          .total_bytes = d.total_bytes,
          .filename = d.filename,
          .full_path = d.full_path,
          .url = d.url,
      });
    }
    state.recent_blocks = engine.poll_audit_log(8);

    if (state.engine_has_extensions) {
      sync_extension_tabs_json();
      state.extensions = engine.poll_extensions();
      state.extension_menus = engine.poll_extension_menus();
      process_extension_actions();
    }
  }

  void update_window_title() {
    std::string desired = "Progressive Browser";
    // Critique #68: hide active page title from X11/Wayland _NET_WM_NAME when
    // privacy.window.mask_os_title is enabled.
    if (!state.prefs.mask_os_window_title) {
      if (const tab *active = state.current_tab(); active && !active->title.empty())
        desired = active->title + " — Progressive Browser";
    }
    if (desired != last_window_title) {
      last_window_title = std::move(desired);
      pb_window_set_title(last_window_title.c_str());
    }
  }

  void before_frame() {
    if (pb_platform_consume_bg_flush())
      flush_profile();
    if (pb_platform_consume_android_back())
      apply_request(android_back{});
    if (const int pinch = pb_platform_consume_pinch_steps(); pinch != 0)
      apply_request(zoom_change{pinch * 10});
    engine.pump();
    for (const request &one : queue.drain())
      apply_request(one);
    sync_engine_metadata();
    update_window_title();
    if (dirty && !state.ephemeral_mode) {
      const auto elapsed = std::chrono::steady_clock::now() - dirty_since;
      if (elapsed >= std::chrono::milliseconds(1500))
        flush_profile();
    }
    const auto &bounds = scene.root().fState.fBounds;
    const float w = bounds.width() > 1.0f ? bounds.width() : initial_width;
    const float h = bounds.height() > 1.0f ? bounds.height() : initial_height;
    pb_platform_get_safe_insets(h, &state.safe_inset_top,
                                &state.safe_inset_bottom);
    const bool new_frame = scene.root().sync(state, &engine, w, h, &queue);
    if (new_frame)
      scene.repaintAll();
  }

  [[nodiscard]] double wake_in() const noexcept {
    return engine.is_live() ? 16.0 : std::numeric_limits<double>::infinity();
  }
};

} // namespace pb::app
