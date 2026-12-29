// SPDX-License-Identifier: AGPL-3.0-only
// pb.requests: typed UI actions queued by controls and drained between frames.
export module pb.requests;

import std;
import splice;
import pb.core;

export namespace pb {

struct select_tab {
  tab_id id{};
};
struct new_tab {
  std::string url;
  tab_container container = tab_container::none;
};
struct close_tab {
  tab_id id{};
};
struct pin_tab {
  tab_id id{};
};
struct duplicate_tab {
  tab_id id{};
};
struct move_tab {
  tab_id id{};
  int delta = 0; // -1 left/up, +1 right/down
};
struct cycle_tab_container {
  tab_id id{};
};
struct close_other_tabs {
  tab_id keep_id{};
};
struct reopen_closed_tab {};
struct cycle_tab {
  int delta = 1;
};
struct scroll_tabs {
  int delta = 0;
};
struct go_back {};
struct go_forward {};
struct go_home {};
struct reload_tab {};
struct stop_load {};
struct navigate {
  std::string input;
};
struct search_submit {
  std::string query;
};
struct toggle_bookmark {};
struct toggle_bookmarks_bar {};
struct toggle_sidebar {};
struct toggle_sidebar_expand {};
struct toggle_vertical_tabs {};
struct set_vertical_tabs {
  bool enabled = false;
};
struct set_sidebar_panel {
  sidebar_panel panel = sidebar_panel::none;
};
struct toggle_app_menu {};
struct toggle_identity_popup {};
struct toggle_downloads_popup {};
struct toggle_tab_tray {};
struct android_back {};
struct toggle_pref_android_bottom_bar {};
struct new_identity {};
struct toggle_reader_mode {};
struct view_page_source {};
struct cycle_librejs_mode {};
struct apply_privacy_preset {
  int preset = 1; // 0=Standard, 1=Strict, 2=Maximum, 3=ZeroJS
};
struct open_about_privacy {};
struct open_about_certificate {};
struct toggle_page_actions {};
struct clean_copy_url {};
struct export_policy_json {};
struct import_policy_json {};
struct export_bookmarks_html {};
struct import_bookmarks_html {};
struct export_encrypted_backup {};
struct import_encrypted_backup {};
struct clear_audit_log {};
struct toggle_tor_proxy {};
struct reload_filter_lists {};
struct toggle_site_override {
  int kind = 0; // 0=jit, 1=webgl, 2=matrix
  std::string host;
};
struct request_close_multiple_tabs {
  int kind = 0; // 0=close window, 1=close other tabs
  tab_id keep_id{};
};
struct confirm_close_tabs_ok {};
struct confirm_close_tabs_cancel {};
struct open_urlbar {};
struct close_urlbar {};
struct open_tab_context_menu {
  tab_id id{};
  float x = 0.0f;
  float y = 0.0f;
};
struct open_page_context_menu {
  float x = 0.0f;
  float y = 0.0f;
  std::string link_url;
  std::string selection;
  bool is_editable = false;
};
struct copy_text {
  std::string text;
};
struct page_copy {};
struct page_paste {};
struct page_select_all {};
struct toggle_find {};
struct close_find {};
struct find_query_submit {
  std::string query;
};
struct find_step {
  bool forward = true;
};
struct toggle_find_opt {
  find_option opt = find_option::highlight_all;
};
struct close_popups {};
struct set_era {
  ui_era era = ui_era::proton;
};
struct set_density {
  ui_density density = ui_density::normal;
};
struct set_scheme {
  color_scheme scheme = color_scheme::dark;
};
struct toggle_scheme {};
struct zoom_change {
  int delta = 0; // 0 resets to 100%
};
struct open_settings {};
struct open_about_config {};
struct open_addons {};
struct toggle_ext_menu {};
struct install_extension {
  std::string path;
};
struct toggle_extension_enabled {
  std::string uuid;
  bool enabled = true;
};
struct remove_extension {
  std::string uuid;
};
struct activate_extension_action {
  std::string uuid;
};
struct open_extension_options {
  std::string uuid;
};
struct close_extension_popup {};
struct click_extension_menu {
  std::string uuid;
  std::string menu_id;
};
struct set_prefs_section {
  std::string section;
};
struct open_prefs_dialog {
  prefs_dialog dialog = prefs_dialog::none;
  bool preset_history = false;
};
struct close_prefs_dialog {};
struct set_draft_proxy_mode {
  int mode = 0;
};
struct toggle_draft_proxy_https_sharing {};
struct set_draft_proxy_socks_version {
  int version = 5;
};
struct toggle_draft_proxy_autologin {};
struct toggle_draft_proxy_socks_remote_dns {};
struct commit_connection_settings {
  int mode = 0;
  std::string http_host;
  int http_port = 0;
  bool https_sharing = true;
  std::string https_host;
  int https_port = 0;
  std::string socks_host;
  int socks_port = 0;
  int socks_version = 5;
  std::string pac_url;
  std::string bypass_list;
  bool autologin = false;
  bool socks_remote_dns = true;
  bool close_dialog = true;
};
struct cycle_font_serif {};
struct cycle_font_sans {};
struct cycle_font_monospace {};
struct cycle_font_monospace_size {};
struct cycle_font_min_size {};
struct toggle_pref_fonts_allow_pages {};
struct set_draft_languages {
  std::string langs;
};
struct commit_languages {
  std::string langs;
};
struct toggle_pref_recommended_perf {};
struct toggle_pref_hw_accel {};
struct toggle_clear_data_opt {
  int which = 0; // 0=cookies, 1=cache, 2=history
};
struct commit_clear_data {};
struct set_draft_perm_value {
  int value = 3;
};
struct commit_permission_dialog {};
struct toggle_draft_image_opt {
  int which = 0; // 0=all,1=webp,2=avif,3=gif,4=svg,5=png,6=jpeg,7=bmp_ico,8=strip_accept
};
struct commit_image_blocking {
  std::string custom_exts;
};
struct toggle_pref_image_opt {
  int which = 0; // 0=all,1=webp,2=avif,3=gif,4=svg,5=png,6=jpeg,7=bmp_ico,8=strip_accept
};
struct set_image_blocked_extensions {
  std::string exts;
};
struct toggle_pref_restore_session {};
struct set_default_zoom {
  int delta = 0; // 0 resets to 100%, +/-10 steps
};
struct toggle_pref_zoom_text_only {};
struct toggle_pref_open_links_in_tabs {};
struct toggle_pref_switch_to_new_tabs {};
struct toggle_pref_confirm_close_tabs {};
struct toggle_pref_container_tabs {};
struct set_downloads_always_ask {
  bool ask = false;
};
struct set_downloads_dir {
  std::string dir;
};
struct cycle_default_font_family {};
struct cycle_default_font_size {};
struct cycle_accept_languages {};
struct toggle_pref_spellcheck {};
struct toggle_pref_autoscroll {};
struct toggle_pref_smooth_scroll {};
struct toggle_pref_caret_browsing {};
struct toggle_pref_find_as_you_type {};
struct set_proxy_mode {
  int mode = 0;
};
struct set_proxy_server {
  std::string server;
};
struct set_doh_mode {
  int mode = 1;
};
struct cycle_doh_provider {};
struct set_homepage_url {
  std::string url;
};
struct set_homepage_to_current {};
struct restore_home_defaults {};
struct toggle_pref_newtab_use_home {};
struct set_newtab_use_home {
  bool use_home = true;
};
struct toggle_pref_home_show_search {};
struct toggle_pref_home_show_shortcuts {};
struct toggle_pref_home_show_recent {};
struct set_search_engine {
  std::string engine;
};
struct cycle_search_engine {};
struct toggle_pref_separate_search_bar {};
struct set_separate_search_bar {
  bool separate = false;
};
struct toggle_pref_search_suggestions {};
struct toggle_pref_suggest_open_tabs {};
struct toggle_pref_suggest_bookmarks {};
struct toggle_pref_suggest_history {};
struct set_tracking_protection {
  int level = 1; // 0=off, 1=standard, 2=strict, 3=custom
};
struct toggle_pref_block_tracking_content {};
struct toggle_pref_https_only {};
struct set_https_only {
  bool enabled = false;
};
struct toggle_pref_send_dnt {};
struct toggle_pref_send_gpc {};
struct set_referer_policy {
  int level = 1; // 0=default, 1=origin cross-site, 2=strip all
};
struct cycle_history_mode {};
struct toggle_pref_save_history {};
struct toggle_pref_clear_history_on_close {};
struct toggle_pref_clear_cookies_on_close {};
struct toggle_pref_ephemeral_cache {};
struct toggle_pref_block_pings {};
struct toggle_pref_block_3p_cookies {};
struct toggle_pref_block_popups {};
struct toggle_pref_javascript {};
struct toggle_pref_webrtc_leak {};
struct open_primary_password_dialog {
  int mode = 0; // 0=set, 1=change, 2=remove, 3=unlock
};
struct commit_primary_password {
  int mode = 0;
  std::string current_pw;
  std::string new_pw;
  std::string confirm_pw;
};
struct lock_vault {};
struct toggle_pref_isolate_nss {};
struct toggle_pref_fp_rfp {};
struct toggle_pref_fp_canvas {};
struct toggle_pref_fp_webgl {};
struct toggle_pref_fp_audio {};
struct toggle_pref_fp_hardware {};
struct toggle_pref_fp_timezone {};
struct toggle_pref_fp_letterboxing {};
struct toggle_pref_net_guard {
  int which = 0; // 0..5=Block1, 6..7=Block4, 8..15=Block5, 16..24=Wave2 (#23-#40), 25..32=Wave3 (#41-#56), 33..40=Wave4 (#57-#70)
};
struct set_container_proxy {
  std::string container;
  std::string rule;
};
struct cycle_permission {
  int which = 0; // 0=geo, 1=cam, 2=mic, 3=notif, 4=autoplay, 5=clipboard
};
struct set_config_filter {
  std::string query;
};
struct save_profile_now {};
struct clear_history {};
struct clear_cookies {
  std::string container = "all";
};
struct clear_all_site_data {};
struct window_minimize {};
struct window_maximize {};
struct window_close {};

using request = spl::variant<
    select_tab,
    new_tab,
    close_tab,
    pin_tab,
    duplicate_tab,
    move_tab,
    cycle_tab_container,
    close_other_tabs,
    reopen_closed_tab,
    cycle_tab,
    scroll_tabs,
    go_back,
    go_forward,
    go_home,
    reload_tab,
    stop_load,
    navigate,
    search_submit,
    toggle_bookmark,
    toggle_bookmarks_bar,
    toggle_sidebar,
    toggle_sidebar_expand,
    toggle_vertical_tabs,
    set_vertical_tabs,
    set_sidebar_panel,
    toggle_app_menu,
    toggle_identity_popup,
    toggle_downloads_popup,
    open_urlbar,
    close_urlbar,
    open_tab_context_menu,
    open_page_context_menu,
    copy_text,
    page_copy,
    page_paste,
    page_select_all,
    toggle_find,
    close_find,
    find_query_submit,
    find_step,
    toggle_find_opt,
    close_popups,
    set_era,
    set_density,
    set_scheme,
    toggle_scheme,
    zoom_change,
    open_settings,
    open_about_config,
    open_addons,
    toggle_ext_menu,
    install_extension,
    toggle_extension_enabled,
    remove_extension,
    activate_extension_action,
    open_extension_options,
    close_extension_popup,
    click_extension_menu,
    set_prefs_section,
    open_prefs_dialog,
    close_prefs_dialog,
    set_draft_proxy_mode,
    toggle_draft_proxy_https_sharing,
    set_draft_proxy_socks_version,
    toggle_draft_proxy_autologin,
    toggle_draft_proxy_socks_remote_dns,
    commit_connection_settings,
    cycle_font_serif,
    cycle_font_sans,
    cycle_font_monospace,
    cycle_font_monospace_size,
    cycle_font_min_size,
    toggle_pref_fonts_allow_pages,
    set_draft_languages,
    commit_languages,
    toggle_pref_recommended_perf,
    toggle_pref_hw_accel,
    toggle_clear_data_opt,
    commit_clear_data,
    set_draft_perm_value,
    commit_permission_dialog,
    toggle_draft_image_opt,
    commit_image_blocking,
    toggle_pref_image_opt,
    set_image_blocked_extensions,
    toggle_pref_restore_session,
    set_default_zoom,
    toggle_pref_zoom_text_only,
    toggle_pref_open_links_in_tabs,
    toggle_pref_switch_to_new_tabs,
    toggle_pref_confirm_close_tabs,
    toggle_pref_container_tabs,
    set_downloads_always_ask,
    set_downloads_dir,
    cycle_default_font_family,
    cycle_default_font_size,
    cycle_accept_languages,
    toggle_pref_spellcheck,
    toggle_pref_autoscroll,
    toggle_pref_smooth_scroll,
    toggle_pref_caret_browsing,
    toggle_pref_find_as_you_type,
    set_proxy_mode,
    set_proxy_server,
    set_doh_mode,
    cycle_doh_provider,
    set_homepage_url,
    set_homepage_to_current,
    restore_home_defaults,
    toggle_pref_newtab_use_home,
    set_newtab_use_home,
    toggle_pref_home_show_search,
    toggle_pref_home_show_shortcuts,
    toggle_pref_home_show_recent,
    set_search_engine,
    cycle_search_engine,
    toggle_pref_separate_search_bar,
    set_separate_search_bar,
    toggle_pref_search_suggestions,
    toggle_pref_suggest_open_tabs,
    toggle_pref_suggest_bookmarks,
    toggle_pref_suggest_history,
    set_tracking_protection,
    toggle_pref_block_tracking_content,
    toggle_pref_https_only,
    set_https_only,
    toggle_pref_send_dnt,
    toggle_pref_send_gpc,
    set_referer_policy,
    cycle_history_mode,
    toggle_pref_save_history,
    toggle_pref_clear_history_on_close,
    toggle_pref_clear_cookies_on_close,
    toggle_pref_ephemeral_cache,
    toggle_pref_block_pings,
    toggle_pref_block_3p_cookies,
    toggle_pref_block_popups,
    toggle_pref_javascript,
    toggle_pref_webrtc_leak,
    open_primary_password_dialog,
    commit_primary_password,
    lock_vault,
    toggle_pref_isolate_nss,
    toggle_pref_fp_rfp,
    toggle_pref_fp_canvas,
    toggle_pref_fp_webgl,
    toggle_pref_fp_audio,
    toggle_pref_fp_hardware,
    toggle_pref_fp_timezone,
    toggle_pref_fp_letterboxing,
    toggle_pref_net_guard,
    set_container_proxy,
    cycle_permission,
    set_config_filter,
    save_profile_now,
    clear_history,
    clear_cookies,
    clear_all_site_data,
    window_minimize,
    window_maximize,
    window_close,
    toggle_tab_tray,
    android_back,
    toggle_pref_android_bottom_bar,
    new_identity,
    toggle_reader_mode,
    view_page_source,
    cycle_librejs_mode,
    apply_privacy_preset,
    open_about_privacy,
    open_about_certificate,
    toggle_page_actions,
    clean_copy_url,
    export_policy_json,
    import_policy_json,
    export_bookmarks_html,
    import_bookmarks_html,
    export_encrypted_backup,
    import_encrypted_backup,
    clear_audit_log,
    toggle_tor_proxy,
    reload_filter_lists,
    toggle_site_override,
    request_close_multiple_tabs,
    confirm_close_tabs_ok,
    confirm_close_tabs_cancel>;

class requests {
public:
  void ask(request one) { fQueue.push_back(std::move(one)); }

  [[nodiscard]] std::vector<request> drain() {
    std::vector<request> out;
    out.swap(fQueue);
    return out;
  }

  [[nodiscard]] bool empty() const noexcept { return fQueue.empty(); }

private:
  std::vector<request> fQueue;
};

} // namespace pb
