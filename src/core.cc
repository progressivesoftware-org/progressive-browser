// SPDX-License-Identifier: AGPL-3.0-only
// pb.core: typed browser model independent of any UI era or engine backend.
export module pb.core;

import std;

export namespace pb {

enum class ui_era {
  proton,
  nova,
  photon,
  australis,
};

enum class color_scheme {
  dark,
  light,
};

enum class ui_density {
  compact,
  normal,
  touch,
};

enum class find_option {
  highlight_all,
  match_case,
  match_diacritics,
  whole_words,
};

enum class sidebar_panel {
  none,
  bookmarks,
  history,
};

enum class context_menu_kind {
  none,
  tab,
  page,
};

// Firefox Multi-Account Container identities.
enum class tab_container {
  none,
  personal,
  work,
  banking,
  shopping,
};

// Classic Firefox about:preferences modal SubDialogs.
enum class prefs_dialog {
  none,
  connection,
  fonts,
  languages,
  clear_data,
  primary_password,
  certificates,
  perm_location,
  perm_camera,
  perm_microphone,
  perm_notifications,
  perm_autoplay,
  perm_clipboard,
  perm_images,
};

struct tab_id {
  std::uint64_t value = 0;
  friend constexpr bool operator==(tab_id, tab_id) = default;
};

struct tab {
  tab_id id{};
  std::string title;
  std::string url;
  std::vector<std::string> history;
  std::size_t history_index = 0;
  bool pinned = false;
  bool loading = false;
  bool secure = true;
  bool bookmarked = false;
  bool engine_can_go_back = false;
  bool engine_can_go_forward = false;
  int zoom_percent = 100;
  int blocked_trackers = 0;
  int blocked_images = 0;
  int blocked_popups = 0;
  int https_upgrades = 0;
  int blocked_local_requests = 0;
  int stripped_tracking_params = 0;
  int librejs_free_scripts = 0;
  int librejs_blocked_scripts = 0;
  std::string tls_version;
  std::string tls_cipher;
  std::string tls_subject;
  std::string tls_issuer;
  std::string tls_fingerprint;
  tab_container container = tab_container::none;
  std::uint64_t last_context_menu_rev = 0;
  std::uint64_t last_popup_rev = 0;
  bool bg_hidden = false;
  bool bg_frozen = false;
  std::chrono::steady_clock::time_point last_active_tp =
      std::chrono::steady_clock::now();

  [[nodiscard]] bool can_go_back() const noexcept {
    return engine_can_go_back || history_index > 0;
  }
  [[nodiscard]] bool can_go_forward() const noexcept {
    return engine_can_go_forward || history_index + 1 < history.size();
  }
};

struct audit_log_entry {
  std::uint64_t seq = 0;
  std::string reason;
  std::string host;
};

struct bookmark_item {
  std::string title;
  std::string url;
};

struct history_entry {
  std::string title;
  std::string url;
};

struct download_entry {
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

struct extension_entry {
  std::string uuid;
  std::string gecko_id;
  std::string name;
  std::string version;
  std::string description;
  std::string action_title;
  std::string popup_url;
  std::string options_url;
  std::string badge_text;
  std::string badge_color = "#4A6CF7";
  int manifest_version = 2;
  bool enabled = true;
  bool bg_running = false;
  int content_script_count = 0;
  int webrequest_hook_count = 0;
  int dnr_rule_count = 0;
  int blocked_count = 0;
  int menu_count = 0;
  int dynamic_cs_count = 0;
  int filter_count = 0;
  int icon_w = 0;
  int icon_h = 0;
  std::uint64_t icon_rev = 0;
};

struct extension_menu_entry {
  std::string ext_uuid;
  std::string ext_name;
  std::string menu_id;
  std::string title;
  std::string contexts;
};

struct find_state {
  bool open = false;
  std::string query;
  bool highlight_all = false;
  bool match_case = false;
  bool match_diacritics = false;
  bool whole_words = false;
  int current_match = 0;
  int total_matches = 0;
};

struct context_menu_state {
  context_menu_kind kind = context_menu_kind::none;
  float x = 0.0f;
  float y = 0.0f;
  tab_id target_tab{};
  std::string link_url;
  std::string selection;
  bool is_editable = false;

  [[nodiscard]] bool open() const noexcept {
    return kind != context_menu_kind::none;
  }
};

struct browser_prefs {
  // General & Tabs
  bool restore_session = true;
  int default_zoom_percent = 100;
  bool zoom_text_only = false;
  bool open_links_in_tabs = true;
  bool switch_to_new_tabs = true;
  bool confirm_close_multiple_tabs = false;
  bool enable_container_tabs = true;
  bool downloads_always_ask = false;
  std::string downloads_dir = "~/Downloads";

  // Language, Fonts, Performance & Browsing
  std::string default_font_family = "Sans-serif";
  int default_font_size = 16;
  std::string font_serif = "DejaVu Serif";
  std::string font_sans = "DejaVu Sans";
  std::string font_monospace = "DejaVu Sans Mono";
  int font_monospace_size = 13;
  int font_min_size = 0; // 0 = None
  bool fonts_allow_pages = true;
  std::string accept_languages = "en-US,en";
  bool spellcheck_enabled = true;
  bool use_recommended_performance = true;
  bool hardware_acceleration = true;
  bool browsing_autoscroll = true;
  bool browsing_smooth_scroll = true;
  bool caret_browsing = false;
  bool find_as_you_type = false;

  // Network Settings (Connection Settings SubDialog — exact Firefox fields)
  int proxy_mode = 0; // 0=No proxy, 1=Auto-detect, 2=System, 3=Manual, 4=PAC URL
  std::string proxy_server; // computed/legacy manual proxy rule
  std::string proxy_http_host;
  int proxy_http_port = 0;
  bool proxy_https_sharing = true;
  std::string proxy_https_host;
  int proxy_https_port = 0;
  std::string proxy_socks_host;
  int proxy_socks_port = 0;
  int proxy_socks_version = 5; // 4 or 5
  std::string proxy_pac_url;
  std::string proxy_bypass_list = ".local, 192.168.0.0/16";
  bool proxy_autologin = false;
  bool proxy_socks_remote_dns = true;

  // DNS over HTTPS (Privacy & Security — exact Firefox 4-mode model)
  int doh_mode = 1; // 0=Off, 1=Default Protection, 2=Increased Protection, 3=Max Protection
  std::string doh_provider = "mullvad";

  // Home (about:newtab)
  std::string homepage_url = "about:newtab";
  bool newtab_use_home = true;
  bool home_show_search = true;
  bool home_show_shortcuts = true;
  bool home_show_recent = true;

  // Search & Urlbar
  std::string search_engine = "duckduckgo";
  bool separate_search_bar = false;
  bool provide_search_suggestions = false;
  bool suggest_open_tabs = true;
  bool suggest_bookmarks = true;
  bool suggest_history = true;

  // Privacy & Security (live-enforced in Chromium/CEF)
  int tracking_protection = 1; // 0=Off, 1=Standard, 2=Strict, 3=Custom
  bool block_tracking_content = true;
  bool https_only = false;
  bool send_dnt = true;
  bool send_gpc = true;
  int trim_referer = 1; // 0=Default, 1=Strict cross-origin, 2=Strip all
  bool block_hyperlink_auditing = true;
  bool block_third_party_cookies = true;
  bool block_popups = true;
  bool javascript_enabled = true;
  bool webrtc_disable_non_proxied_udp = true;

  // Permissions (1=Allow, 2=Block, 3=Ask)
  int perm_geolocation = 3;
  int perm_camera = 3;
  int perm_microphone = 3;
  int perm_notifications = 2;
  int perm_autoplay = 1; // 0=Allow Audio & Video, 1=Block Audio, 2=Block Audio & Video
  int perm_clipboard = 3;

  // History, Cookies & Profile
  int history_mode = 0; // 0=Remember history, 1=Never remember, 2=Custom
  bool save_history = true;
  bool clear_history_on_close = false;
  bool clear_cookies_on_close = false;
  bool ephemeral_engine_cache = false;

  // Profile Autonomy: Local Primary Password Vault & Isolated NSS CertDB
  bool primary_password_enabled = false;
  bool isolate_nss_certdb = true;

  // Cromite / RFP Anti-Fingerprinting Hardening (Stage 1b engine + runtime)
  bool fp_resist_fingerprinting = true;
  bool fp_canvas_noise = true;
  bool fp_webgl_mask = true;
  bool fp_audio_noise = true;
  bool fp_cap_hardware = true;
  bool fp_spoof_timezone_utc = false;
  bool fp_letterboxing = false;

  // Image Type & Extension Blocking (live 3-layer Chromium filter)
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

  // Block 1 Chromium Network Hardening (#1 - #5)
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

  // Block 4 Local Privacy, Forensics & Service Workers (#16 - #18)
  bool sqlite_secure_delete = true;
  bool block_service_workers = true;

  // Block 5 Engine Security, Sandboxing & Resource Control (#19 - #22)
  bool jit_default_disabled = false;
  bool webgl_default_disabled = false;
  std::string jit_allowlist;
  std::string webgl_allowlist;
  bool matrix_firewall_enabled = false;
  std::uint32_t matrix_block_mask = 0x9Bu; // 3P script/frame/ws/font/wasm
  std::string matrix_allowlist;
  bool freeze_background_tabs = true;

  // Wave 2 Hardening (#23 - #40)
  bool block_compression_dict = true;
  bool strip_auth_on_redirect = true;
  bool block_csp_reports = true;
  bool block_origin_trials = true;
  bool block_external_protocols = true;
  bool block_mixed_content = true;
  bool offline_mode = false;
  bool container_auto_purge = false;
  bool force_nosniff = true;

  // Wave 3 Hardening (#41 - #56)
  bool webrtc_hard_disable = false;
  bool disable_ipv6 = false;
  bool block_dns_rebinding = true;
  bool block_storage_access_api = true;
  bool block_clipboard_read = true;
  bool strip_3p_etag = true;
  bool enforce_coop_same_origin = false;
  bool block_url_credentials = true;

  // Wave 4 Hardening (#57 - #70)
  bool tls_min_1_3 = false;
  int cookie_max_days = 7;
  bool disable_shared_array_buffer = true;
  bool disable_wasm_simd_gc = false;
  bool disable_media_preload = true;
  bool block_mixed_forms = true;
  bool mask_os_window_title = true;
  int v8_max_heap_mb = 1024;

  // Wave 5 Hardening (#71 - #84)
  bool disallow_cross_site_referrer_relax = true;
  bool disable_disk_code_cache = true;
  int storage_quota_cap_mb = 512;
  bool disable_media_capture_stream = true;
  bool disable_pointer_lock = true;
  bool block_back_hijack_beforeunload = true;
  bool force_allow_paste = true;
  bool force_context_menu = false;
  int remote_fonts_mode = 1; // 0=all, 1=first-party, 2=none
  bool inject_upgrade_insecure_requests = true;
  bool inject_baseline_csp = true;

  // Wave 6 Hardening (#85 - #98)
  bool strip_http_link_preload = true;
  bool disable_ws_deflate = true;
  bool strip_pac_url_path = true;
  bool spoof_navigator_online = true;
  bool disable_eme = true;
  bool disable_cookie_store = true;
  bool disable_cross_tab_sync = false;
  bool disable_fullscreen_api = false;
  bool disable_video_pip = true;

  // Android / Mobile UX preferences
  bool android_bottom_toolbar = true;

  // FOSS & Privacy Enthusiast features (Wave C)
  int librejs_mode = 1;            // 0=Off, 1=Audit Free vs Non-Free JS, 2=Enforce Free JS Only
  bool reader_mode = false;        // Built-in distraction-free Reader Mode (F9)
  int security_preset = 1;         // 0=Standard, 1=Strict (LibreWolf), 2=Maximum (Tor/Mullvad), 3=Zero-JS Paranoid
};

struct browser_state {
  ui_era era = ui_era::proton;
  color_scheme scheme = color_scheme::dark;
  ui_density density = ui_density::normal;
  browser_prefs prefs{};

  // Profile persistence & autonomous local vault metadata.
  bool ephemeral_mode = false;
  std::string profile_dir;
  bool engine_persistent = false;
  bool engine_has_js = true;
  bool engine_jitless = false;
  bool engine_has_extensions = true;
  bool engine_has_tls = true;
  bool is_android = false;
  std::string engine_id = "stub";
  std::string js_engine_name = "None";
  std::string tls_backend_name = "None";
  std::string last_saved_status = "Unsaved";
  bool vault_present = false;
  bool vault_unlocked = false;
  bool vault_self_test_ok = false;
  int vault_dialog_mode = 0; // 0=set, 1=change, 2=remove, 3=unlock
  std::string vault_profile_key_hex;
  std::string vault_status_msg;
  std::string nss_db_path;
  std::string prefs_section = "general"; // general|home|search|privacy|containers
  std::uint64_t prefs_section_rev = 0;
  prefs_dialog active_prefs_dialog = prefs_dialog::none;
  std::uint64_t prefs_dialog_rev = 0;
  // Draft state for modal Firefox SubDialogs (committed on OK / Save / Clear).
  int draft_proxy_mode = 0;
  bool draft_proxy_https_sharing = true;
  int draft_proxy_socks_version = 5;
  bool draft_proxy_autologin = false;
  bool draft_proxy_socks_remote_dns = true;
  std::string draft_accept_languages = "en-US,en";
  int draft_perm_value = 3;
  bool draft_image_block_all = false;
  bool draft_image_block_webp = false;
  bool draft_image_block_avif = false;
  bool draft_image_block_gif = false;
  bool draft_image_block_svg = false;
  bool draft_image_block_png = false;
  bool draft_image_block_jpeg = false;
  bool draft_image_block_bmp_ico = false;
  bool draft_image_filter_strip_accept = true;
  bool clear_data_cookies = true;
  bool clear_data_cache = true;
  bool clear_data_history = false;
  std::string config_filter;
  std::string privacy_feedback;

  std::vector<tab> tabs;
  tab_id active_tab{};
  std::uint64_t next_tab_id = 1;
  int tab_scroll_offset = 0;
  std::vector<tab> recently_closed;

  std::vector<bookmark_item> bookmarks;
  std::vector<history_entry> history_log;
  std::vector<download_entry> downloads;
  std::vector<extension_entry> extensions;
  std::vector<extension_menu_entry> extension_menus;
  std::string ext_status_msg;
  bool ext_menu_open = false;
  std::string active_ext_popup_uuid;
  std::string active_ext_popup_title;

  bool show_bookmarks_bar = true;
  bool vertical_tabs = false;
  bool sidebar_open = false;
  bool sidebar_expanded = true;
  sidebar_panel active_sidebar_panel = sidebar_panel::none;

  bool app_menu_open = false;
  bool identity_popup_open = false;
  bool downloads_popup_open = false;
  bool tab_tray_open = false;
  bool page_actions_open = false;
  bool confirm_close_tabs_open = false;
  int confirm_close_kind = 0; // 0=close window, 1=close other tabs
  tab_id confirm_close_keep_id{};
  std::string policy_feedback;
  int loaded_filter_rules = 0;
  std::vector<audit_log_entry> recent_blocks;
  bool urlbar_open = false;
  float safe_inset_top = 0.0f;
  float safe_inset_bottom = 0.0f;
  int active_cursor_type = 0;
  std::string urlbar_query;
  std::optional<tab_id> forced_preview_tab;
  context_menu_state context_menu{};
  find_state find{};
  std::string status_text;

  [[nodiscard]] const tab *find_tab(tab_id id) const noexcept {
    for (const tab &one : tabs)
      if (one.id == id)
        return &one;
    return nullptr;
  }

  [[nodiscard]] tab *find_tab(tab_id id) noexcept {
    for (tab &one : tabs)
      if (one.id == id)
        return &one;
    return nullptr;
  }

  [[nodiscard]] const tab *current_tab() const noexcept {
    if (const tab *found = find_tab(active_tab))
      return found;
    return tabs.empty() ? nullptr : &tabs.front();
  }

  [[nodiscard]] tab *current_tab() noexcept {
    if (tab *found = find_tab(active_tab))
      return found;
    return tabs.empty() ? nullptr : &tabs.front();
  }
};

[[nodiscard]] constexpr std::string_view era_name(ui_era era) noexcept {
  switch (era) {
  case ui_era::proton:
    return "Proton (Firefox 136+)";
  case ui_era::nova:
    return "Nova (Firefox 2026)";
  case ui_era::photon:
    return "Photon (Firefox 57-88)";
  case ui_era::australis:
    return "Australis (Firefox 29-56)";
  }
  return "Proton";
}

[[nodiscard]] constexpr std::string_view era_key(ui_era era) noexcept {
  switch (era) {
  case ui_era::proton:
    return "proton";
  case ui_era::nova:
    return "nova";
  case ui_era::photon:
    return "photon";
  case ui_era::australis:
    return "australis";
  }
  return "proton";
}

[[nodiscard]] constexpr std::string_view scheme_name(color_scheme scheme) noexcept {
  switch (scheme) {
  case color_scheme::dark:
    return "Dark";
  case color_scheme::light:
    return "Light";
  }
  return "Dark";
}

[[nodiscard]] constexpr std::string_view scheme_key(color_scheme scheme) noexcept {
  return scheme == color_scheme::light ? "light" : "dark";
}

[[nodiscard]] constexpr std::string_view density_name(ui_density density) noexcept {
  switch (density) {
  case ui_density::compact:
    return "Compact";
  case ui_density::normal:
    return "Normal";
  case ui_density::touch:
    return "Touch";
  }
  return "Normal";
}

[[nodiscard]] constexpr std::string_view density_key(ui_density density) noexcept {
  switch (density) {
  case ui_density::compact:
    return "compact";
  case ui_density::normal:
    return "normal";
  case ui_density::touch:
    return "touch";
  }
  return "normal";
}

[[nodiscard]] constexpr std::string_view container_name(tab_container c) noexcept {
  switch (c) {
  case tab_container::none:
    return "Default";
  case tab_container::personal:
    return "Personal";
  case tab_container::work:
    return "Work";
  case tab_container::banking:
    return "Banking";
  case tab_container::shopping:
    return "Shopping";
  }
  return "Default";
}

[[nodiscard]] constexpr std::string_view container_key(tab_container c) noexcept {
  switch (c) {
  case tab_container::none:
    return "none";
  case tab_container::personal:
    return "personal";
  case tab_container::work:
    return "work";
  case tab_container::banking:
    return "banking";
  case tab_container::shopping:
    return "shopping";
  }
  return "none";
}

// Official Firefox Multi-Account Container indicator colors (ARGB).
[[nodiscard]] constexpr std::uint32_t container_colour(tab_container c) noexcept {
  switch (c) {
  case tab_container::none:
    return 0x00000000u;
  case tab_container::personal:
    return 0xFF37ADFFu; // Blue
  case tab_container::work:
    return 0xFFFF9F00u; // Orange
  case tab_container::banking:
    return 0xFF51CD00u; // Green
  case tab_container::shopping:
    return 0xFFFF4BDAu; // Pink
  }
  return 0x00000000u;
}

[[nodiscard]] constexpr tab_container next_container(tab_container c) noexcept {
  switch (c) {
  case tab_container::none:
    return tab_container::personal;
  case tab_container::personal:
    return tab_container::work;
  case tab_container::work:
    return tab_container::banking;
  case tab_container::banking:
    return tab_container::shopping;
  case tab_container::shopping:
    return tab_container::none;
  }
  return tab_container::none;
}

[[nodiscard]] inline std::optional<ui_era> era_of(std::string_view text) noexcept {
  struct entry {
    std::string_view key;
    ui_era value;
  };
  static constexpr std::array<entry, 4> table{{
      {"proton", ui_era::proton},
      {"nova", ui_era::nova},
      {"photon", ui_era::photon},
      {"australis", ui_era::australis},
  }};
  for (const entry &one : table)
    if (one.key == text)
      return one.value;
  return std::nullopt;
}

[[nodiscard]] inline std::optional<color_scheme>
scheme_of(std::string_view text) noexcept {
  if (text == "dark")
    return color_scheme::dark;
  if (text == "light")
    return color_scheme::light;
  return std::nullopt;
}

[[nodiscard]] inline std::optional<ui_density>
density_of(std::string_view text) noexcept {
  if (text == "compact")
    return ui_density::compact;
  if (text == "normal")
    return ui_density::normal;
  if (text == "touch")
    return ui_density::touch;
  return std::nullopt;
}

[[nodiscard]] inline tab_container container_of(std::string_view text) noexcept {
  if (text == "personal")
    return tab_container::personal;
  if (text == "work")
    return tab_container::work;
  if (text == "banking")
    return tab_container::banking;
  if (text == "shopping")
    return tab_container::shopping;
  return tab_container::none;
}

[[nodiscard]] constexpr bool is_internal_page(std::string_view url) noexcept {
  return url == "about:preferences" || url == "about:config" ||
         url == "about:newtab" || url == "about:addons" ||
         url == "about:privacy" || url == "about:certificate";
}

[[nodiscard]] constexpr std::string_view
internal_page_title(std::string_view url) noexcept {
  if (url == "about:config")
    return "Advanced Preferences";
  if (url == "about:newtab")
    return "New Tab";
  if (url == "about:addons")
    return "Add-ons Manager";
  if (url == "about:privacy")
    return "Privacy & Security Dashboard";
  if (url == "about:certificate")
    return "TLS Certificate Inspector";
  return "Settings";
}

[[nodiscard]] constexpr std::string_view
librejs_mode_name(int mode) noexcept {
  if (mode <= 0)
    return "Off";
  if (mode >= 2)
    return "Enforce Free JS Only";
  return "Audit Free vs Non-Free JS";
}

[[nodiscard]] constexpr std::string_view
security_preset_name(int preset) noexcept {
  switch (preset) {
  case 0:
    return "Standard";
  case 2:
    return "Maximum (Tor / Mullvad)";
  case 3:
    return "Zero-JS Paranoid";
  default:
    return "Strict (LibreWolf)";
  }
}

[[nodiscard]] constexpr std::string_view
search_engine_name(std::string_view key) noexcept {
  if (key == "duckduckgo-html")
    return "DuckDuckGo HTML (Zero-JS)";
  if (key == "mojeek")
    return "Mojeek (Independent)";
  if (key == "searxng")
    return "SearXNG (FOSS Meta)";
  if (key == "startpage")
    return "Startpage";
  if (key == "brave")
    return "Brave Search";
  if (key == "kagi")
    return "Kagi";
  if (key == "wikipedia")
    return "Wikipedia";
  if (key == "google")
    return "Google";
  return "DuckDuckGo";
}

[[nodiscard]] inline std::string
build_search_url(std::string_view engine_key, std::string_view query) {
  std::string encoded;
  encoded.reserve(query.size() + 16);
  for (unsigned char c : query) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      encoded.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      encoded.push_back('+');
    } else {
      static constexpr char hex[] = "0123456789ABCDEF";
      encoded.push_back('%');
      encoded.push_back(hex[(c >> 4) & 0xFu]);
      encoded.push_back(hex[c & 0xFu]);
    }
  }
  if (engine_key == "duckduckgo-html")
    return "https://html.duckduckgo.com/html/?q=" + encoded;
  if (engine_key == "mojeek")
    return "https://www.mojeek.com/search?q=" + encoded;
  if (engine_key == "searxng")
    return "https://searx.be/search?q=" + encoded;
  if (engine_key == "startpage")
    return "https://www.startpage.com/do/search?q=" + encoded;
  if (engine_key == "brave")
    return "https://search.brave.com/search?q=" + encoded;
  if (engine_key == "kagi")
    return "https://kagi.com/search?q=" + encoded;
  if (engine_key == "wikipedia")
    return "https://en.wikipedia.org/wiki/Special:Search?search=" + encoded;
  if (engine_key == "google")
    return "https://www.google.com/search?q=" + encoded;
  return "https://duckduckgo.com/?q=" + encoded;
}

[[nodiscard]] constexpr std::string_view
tracking_level_name(int level) noexcept {
  if (level <= 0)
    return "Off";
  if (level == 1)
    return "Standard";
  if (level == 2)
    return "Strict";
  return "Custom";
}

[[nodiscard]] constexpr std::string_view
referer_policy_name(int level) noexcept {
  if (level <= 0)
    return "Default";
  if (level >= 2)
    return "Strip All";
  return "Origin Only (Cross-Site)";
}

[[nodiscard]] inline prefs_dialog prefs_dialog_of(std::string_view text) noexcept {
  if (text == "connection") return prefs_dialog::connection;
  if (text == "fonts") return prefs_dialog::fonts;
  if (text == "languages") return prefs_dialog::languages;
  if (text == "clear_data") return prefs_dialog::clear_data;
  if (text == "primary_password") return prefs_dialog::primary_password;
  if (text == "certificates") return prefs_dialog::certificates;
  if (text == "perm_location") return prefs_dialog::perm_location;
  if (text == "perm_camera") return prefs_dialog::perm_camera;
  if (text == "perm_microphone") return prefs_dialog::perm_microphone;
  if (text == "perm_notifications") return prefs_dialog::perm_notifications;
  if (text == "perm_autoplay") return prefs_dialog::perm_autoplay;
  if (text == "perm_clipboard") return prefs_dialog::perm_clipboard;
  if (text == "perm_images") return prefs_dialog::perm_images;
  return prefs_dialog::none;
}

[[nodiscard]] constexpr std::string_view proxy_mode_name(int mode) noexcept {
  switch (mode) {
  case 1: return "Auto-detect proxy settings for this network";
  case 2: return "Use system proxy settings";
  case 3: return "Manual proxy configuration";
  case 4: return "Automatic proxy configuration URL";
  default: return "No proxy";
  }
}

[[nodiscard]] inline std::string
build_chromium_proxy_rules(const browser_prefs &prefs) {
  const auto host_port = [](const std::string &h, int port) {
    if (h.empty())
      return std::string{};
    if (port > 0 && port <= 65535 && h.find(':') == std::string::npos)
      return h + ":" + std::to_string(port);
    return h;
  };
  const std::string http_ep = host_port(prefs.proxy_http_host, prefs.proxy_http_port);
  const std::string https_ep =
      prefs.proxy_https_sharing
          ? http_ep
          : host_port(prefs.proxy_https_host, prefs.proxy_https_port);
  const std::string socks_ep =
      host_port(prefs.proxy_socks_host, prefs.proxy_socks_port);
  const std::string socks_scheme =
      prefs.proxy_socks_version == 4 ? "socks4://" : "socks5://";

  if (http_ep.empty() && https_ep.empty() && !socks_ep.empty()) {
    if (socks_ep.find("://") != std::string::npos)
      return socks_ep;
    return socks_scheme + socks_ep;
  }
  std::string rules;
  if (!http_ep.empty())
    rules += "http=" + http_ep;
  if (!https_ep.empty()) {
    if (!rules.empty()) rules += ';';
    rules += "https=" + https_ep;
  }
  if (!socks_ep.empty()) {
    if (!rules.empty()) rules += ';';
    rules += "socks=";
    rules += (socks_ep.find("://") != std::string::npos)
                 ? socks_ep
                 : (socks_scheme + socks_ep);
  }
  if (!rules.empty())
    return rules;
  return prefs.proxy_server;
}

[[nodiscard]] inline std::string
proxy_summary_line(const browser_prefs &prefs) {
  switch (prefs.proxy_mode) {
  case 1:
    return "Auto-detect proxy settings for this network";
  case 2:
    return "Use system proxy settings";
  case 3: {
    const std::string rules = build_chromium_proxy_rules(prefs);
    return rules.empty() ? "Manual proxy configuration (no host set)"
                         : ("Manual proxy: " + rules);
  }
  case 4:
    return prefs.proxy_pac_url.empty()
               ? "Automatic proxy configuration URL (not set)"
               : ("PAC URL: " + prefs.proxy_pac_url);
  default:
    return "No proxy";
  }
}

[[nodiscard]] constexpr std::string_view doh_mode_name(int mode) noexcept {
  switch (mode) {
  case 0: return "Off";
  case 1: return "Default Protection";
  case 2: return "Increased Protection";
  case 3: return "Max Protection";
  default: return "Default Protection";
  }
}

[[nodiscard]] constexpr std::string_view
doh_provider_name(std::string_view key) noexcept {
  if (key == "mullvad-base")
    return "Mullvad Base (Ad/Tracker Block)";
  if (key == "quad9")
    return "Quad9 (9.9.9.9)";
  if (key == "cloudflare")
    return "Cloudflare (1.1.1.1)";
  if (key == "nextdns")
    return "NextDNS";
  return "Mullvad DNS (No-Log)";
}

[[nodiscard]] constexpr std::string_view
doh_provider_template(std::string_view key) noexcept {
  if (key == "mullvad-base")
    return "https://base.dns.mullvad.net/dns-query";
  if (key == "quad9")
    return "https://dns.quad9.net/dns-query";
  if (key == "cloudflare")
    return "https://mozilla.cloudflare-dns.com/dns-query";
  if (key == "nextdns")
    return "https://dns.nextdns.io/dns-query";
  return "https://dns.mullvad.net/dns-query";
}

[[nodiscard]] inline bool host_in_csv_list(std::string_view csv,
                                           std::string_view host) {
  if (csv.empty() || host.empty())
    return false;
  std::size_t i = 0;
  while (i < csv.size()) {
    while (i < csv.size() &&
           (csv[i] == ' ' || csv[i] == ',' || csv[i] == ';' || csv[i] == '\t'))
      ++i;
    std::size_t j = i;
    while (j < csv.size() && csv[j] != ' ' && csv[j] != ',' && csv[j] != ';' &&
           csv[j] != '\t')
      ++j;
    const std::string_view tok = csv.substr(i, j - i);
    if (!tok.empty() && tok == host)
      return true;
    i = j;
  }
  return false;
}

[[nodiscard]] inline std::string toggle_host_in_csv_list(std::string_view csv,
                                                         std::string_view host) {
  if (host.empty())
    return std::string(csv);
  std::vector<std::string> items;
  bool found = false;
  std::size_t i = 0;
  while (i < csv.size()) {
    while (i < csv.size() &&
           (csv[i] == ' ' || csv[i] == ',' || csv[i] == ';' || csv[i] == '\t'))
      ++i;
    std::size_t j = i;
    while (j < csv.size() && csv[j] != ' ' && csv[j] != ',' && csv[j] != ';' &&
           csv[j] != '\t')
      ++j;
    const std::string_view tok = csv.substr(i, j - i);
    if (!tok.empty()) {
      if (tok == host)
        found = true;
      else
        items.emplace_back(tok);
    }
    i = j;
  }
  if (!found)
    items.emplace_back(host);
  std::string out;
  for (std::size_t k = 0; k < items.size(); ++k) {
    if (k > 0)
      out += ", ";
    out += items[k];
  }
  return out;
}

[[nodiscard]] constexpr std::string_view history_mode_name(int mode) noexcept {
  switch (mode) {
  case 1: return "Never remember history";
  case 2: return "Use custom settings for history";
  default: return "Remember history";
  }
}

[[nodiscard]] constexpr std::string_view
permission_value_name(int val) noexcept {
  if (val == 1)
    return "Allow";
  if (val == 2)
    return "Block";
  return "Ask";
}

[[nodiscard]] constexpr std::string_view
autoplay_policy_name(int val) noexcept {
  if (val <= 0)
    return "Allow Audio and Video";
  if (val >= 2)
    return "Block Audio and Video";
  return "Block Audio";
}

[[nodiscard]] inline std::string
image_blocking_summary(const browser_prefs &prefs) {
  if (prefs.image_block_all)
    return "Block all images";
  std::string out;
  const auto append = [&](std::string_view token) {
    if (!out.empty())
      out += ", ";
    out.append(token);
  };
  if (prefs.image_block_webp) append("WebP");
  if (prefs.image_block_avif) append("AVIF");
  if (prefs.image_block_gif) append("GIF");
  if (prefs.image_block_svg) append("SVG");
  if (prefs.image_block_png) append("PNG");
  if (prefs.image_block_jpeg) append("JPEG");
  if (prefs.image_block_bmp_ico) append("BMP/ICO");
  std::string custom;
  for (char c : prefs.image_blocked_extensions) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
      custom.push_back(c);
  }
  while (!custom.empty() && (custom.front() == ',' || custom.front() == ';'))
    custom.erase(custom.begin());
  while (!custom.empty() && (custom.back() == ',' || custom.back() == ';'))
    custom.pop_back();
  if (!custom.empty())
    append("+" + custom);
  return out.empty() ? "Allow all" : ("Blocking: " + out);
}

[[nodiscard]] constexpr std::string_view
language_label(std::string_view code) noexcept {
  if (code.starts_with("ru"))
    return "Russian (ru-RU, en-US)";
  if (code.starts_with("de"))
    return "German (de-DE, en)";
  if (code.starts_with("fr"))
    return "French (fr-FR, en)";
  if (code.starts_with("ja"))
    return "Japanese (ja-JP, en)";
  if (code.starts_with("es"))
    return "Spanish (es-ES, en)";
  return "English (United States)";
}

struct search_shortcut_match {
  std::string_view engine;
  std::string_view query;
};

[[nodiscard]] inline std::optional<search_shortcut_match>
parse_search_shortcut(std::string_view input) noexcept {
  while (!input.empty() && input.front() == ' ')
    input.remove_prefix(1);
  if (input.size() < 3 || input.front() != '@')
    return std::nullopt;
  const std::size_t sp = input.find(' ');
  if (sp == std::string_view::npos)
    return std::nullopt;
  const std::string_view tag = input.substr(0, sp);
  std::string_view rest = input.substr(sp + 1);
  while (!rest.empty() && rest.front() == ' ')
    rest.remove_prefix(1);
  if (rest.empty())
    return std::nullopt;
  if (tag == "@ddg" || tag == "@duckduckgo")
    return search_shortcut_match{"duckduckgo", rest};
  if (tag == "@sp" || tag == "@startpage")
    return search_shortcut_match{"startpage", rest};
  if (tag == "@brave")
    return search_shortcut_match{"brave", rest};
  if (tag == "@kagi")
    return search_shortcut_match{"kagi", rest};
  if (tag == "@ddgh" || tag == "@lite")
    return search_shortcut_match{"duckduckgo-html", rest};
  if (tag == "@mojeek" || tag == "@mj")
    return search_shortcut_match{"mojeek", rest};
  if (tag == "@searx" || tag == "@sx")
    return search_shortcut_match{"searxng", rest};
  if (tag == "@wiki" || tag == "@wikipedia")
    return search_shortcut_match{"wikipedia", rest};
  if (tag == "@google" || tag == "@g")
    return search_shortcut_match{"google", rest};
  return std::nullopt;
}

struct privacy_audit_result {
  int score = 0; // 0..100
  int passed = 0;
  int total = 14;
  std::string grade;
  std::string missing_hint;
};

[[nodiscard]] inline privacy_audit_result
compute_privacy_audit(const browser_state &state) {
  const auto &pr = state.prefs;
  int pts = 0;
  int passed = 0;
  std::string hints;
  auto add_hint = [&](const char *h) {
    if (!hints.empty())
      hints += ", ";
    hints += h;
  };
  auto check = [&](bool ok, int weight, const char *missing_name) {
    if (ok) {
      pts += weight;
      ++passed;
    } else {
      add_hint(missing_name);
    }
  };
  check(pr.tracking_protection >= 1 && pr.block_tracking_content, 8, "ETP");
  check(pr.https_only, 8, "HTTPS-Only");
  check(pr.doh_mode >= 2, 7, "Encrypted DoH (Increased/Max)");
  check(pr.fp_resist_fingerprinting && pr.fp_canvas_noise && pr.fp_webgl_mask,
        9, "Resist Fingerprinting");
  check(pr.fp_letterboxing, 6, "Letterboxing");
  check(pr.block_local_network_access && pr.block_dns_rebinding, 8,
        "Local-Net & DNS Rebind Guard");
  check(pr.block_third_party_cookies && pr.strip_tracking_params &&
            pr.block_bounce_tracking,
        8, "3P Cookies / Link Stripping");
  check(pr.send_gpc && pr.trim_referer >= 1, 6, "GPC & Referrer Trim");
  check(pr.disable_eme && pr.webrtc_disable_non_proxied_udp, 7,
        "DRM/EME & WebRTC UDP");
  check(pr.isolate_nss_certdb, 6, "Isolated NSS CertDB");
  check(pr.librejs_mode >= 1, 7, "GNU LibreJS");
  check(state.vault_present || state.ephemeral_mode, 6,
        "AEAD Vault / Ephemeral");
  check(pr.block_speculation_prefetch && pr.block_hyperlink_auditing &&
            pr.block_csp_reports,
        6, "No Prefetch/Pings/CSP");
  check(!state.engine_has_js || pr.jit_default_disabled ||
            state.loaded_filter_rules > 0,
        6, "No-JIT / Custom Filter Lists");

  privacy_audit_result res;
  res.score = std::clamp(pts, 0, 100);
  res.passed = passed;
  res.total = 14;
  if (res.score >= 92) res.grade = "A+";
  else if (res.score >= 82) res.grade = "A";
  else if (res.score >= 70) res.grade = "B";
  else if (res.score >= 55) res.grade = "C";
  else res.grade = "D";
  res.missing_hint =
      hints.empty() ? "All 14 FOSS & privacy hardening checks active!"
                    : ("Optional hardening: " + hints);
  return res;
}

// Splits a URL into (scheme_prefix, host, rest) for Firefox-style domain emphasis.
struct url_parts {
  std::string_view prefix;
  std::string_view host;
  std::string_view suffix;
};

[[nodiscard]] constexpr url_parts split_url_domain(std::string_view url) noexcept {
  const std::size_t sep = url.find("://");
  if (sep == std::string_view::npos)
    return {{}, url, {}};
  const std::size_t host_start = sep + 3;
  std::size_t host_end = url.find_first_of("/?#", host_start);
  if (host_end == std::string_view::npos)
    host_end = url.size();
  return {url.substr(0, host_start),
          url.substr(host_start, host_end - host_start),
          url.substr(host_end)};
}

[[nodiscard]] inline browser_state initial_state() {
  browser_state state;
  state.tabs = {
      tab{.id = {1},
          .title = "Progressive Browser — Stage 1a",
          .url = "https://github.com/progressivesoftware-org/progressive-browser",
          .history = {"https://github.com/progressivesoftware-org/progressive-browser"},
          .history_index = 0,
          .secure = true,
          .bookmarked = true,
          .container = tab_container::work},
      tab{.id = {2},
          .title = "GUI Specification — Multi-Era Firefox",
          .url = "https://example.com",
          .history = {"https://example.com"},
          .history_index = 0,
          .secure = true,
          .bookmarked = false,
          .container = tab_container::personal},
      tab{.id = {3},
          .title = "j4niwzis/mux — C++26 Skia Stack",
          .url = "https://github.com/j4niwzis/mux",
          .history = {"https://github.com/j4niwzis/mux"},
          .history_index = 0,
          .secure = true,
          .bookmarked = true},
  };
  state.active_tab = {1};
  state.next_tab_id = 4;
  state.bookmarks = {
      {"Progressive Browser", "https://github.com/progressivesoftware-org/progressive-browser"},
      {"ungoogled-chromium", "https://github.com/ungoogled-software/ungoogled-chromium"},
      {"Cromite", "https://github.com/uazo/cromite"},
      {"mux", "https://github.com/j4niwzis/mux"},
      {"Firefox Source", "https://searchfox.org/mozilla-central/source/browser/themes/shared"},
  };
  state.history_log = {
      {"Progressive Browser — GitHub", "https://github.com/progressivesoftware-org/progressive-browser"},
      {"Example Domain", "https://example.com"},
      {"ungoogled-chromium", "https://github.com/ungoogled-software/ungoogled-chromium"},
      {"j4niwzis/mux", "https://github.com/j4niwzis/mux"},
  };
  state.status_text = "https://github.com/progressivesoftware-org/progressive-browser";
  return state;
}

} // namespace pb
