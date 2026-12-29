// SPDX-License-Identifier: AGPL-3.0-only
// stub_capi.c: no-op engine backend used when building without Chromium/CEF.
#include "pb_engine_capi.h"
#include <stdio.h>
#include <string.h>

int pb_engine_preinit(int argc, char **argv) {
  (void)argc;
  (void)argv;
  return -1;
}

int pb_engine_init(int argc, char **argv, int software_rendering,
                   const char *profile_dir) {
  (void)argc;
  (void)argv;
  (void)software_rendering;
  (void)profile_dir;
  return 0;
}

int pb_engine_is_persistent(void) { return 0; }

void pb_engine_shutdown(void) {}
void pb_engine_pump(void) {}
int pb_engine_is_live(void) { return 0; }
const char *pb_engine_backend_name(void) { return "stub (no CEF)"; }

void pb_engine_get_caps(pb_engine_caps *out_caps) {
  if (!out_caps)
    return;
  memset(out_caps, 0, sizeof(*out_caps));
#if defined(__ANDROID__)
  out_caps->flags |= PB_CAP_ANDROID_TARGET;
#endif
  snprintf(out_caps->engine_id, sizeof(out_caps->engine_id), "stub");
  snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
           "None (UI-only stub build)");
  snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend), "None");
}

int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count) {
  (void)out_items;
  (void)max_count;
  return 0;
}
void pb_engine_apply_policy(const pb_engine_policy *policy) { (void)policy; }
void pb_engine_clear_cookies(const char *container_key) { (void)container_key; }
void pb_engine_clear_cache(void) {}
void pb_engine_rotate_fingerprint_seed(void) {}
int pb_engine_reload_filters(const char *filters_dir) {
  (void)filters_dir;
  return 0;
}
int pb_engine_filter_rule_count(void) { return 0; }
int pb_engine_get_audit_log(pb_engine_audit_entry *out_entries, int max_count) {
  (void)out_entries;
  (void)max_count;
  return 0;
}
void pb_engine_clear_audit_log(void) {}

pb_engine_tab *pb_engine_tab_create(const char *url, int width, int height,
                                    const char *container_key) {
  (void)url;
  (void)width;
  (void)height;
  (void)container_key;
  return NULL;
}
void pb_engine_tab_destroy(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_resize(pb_engine_tab *tab, int width, int height) {
  (void)tab;
  (void)width;
  (void)height;
}
void pb_engine_tab_set_background(pb_engine_tab *tab, int hidden, int freeze) {
  (void)tab;
  (void)hidden;
  (void)freeze;
}
void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url) {
  (void)tab;
  (void)url;
}
void pb_engine_tab_go_back(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_go_forward(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_reload(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_stop_load(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_copy(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_paste(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_select_all(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_set_zoom(pb_engine_tab *tab, int zoom_percent) {
  (void)tab;
  (void)zoom_percent;
}
void pb_engine_tab_find(pb_engine_tab *tab, const char *query, int forward,
                        int match_case, int find_next) {
  (void)tab;
  (void)query;
  (void)forward;
  (void)match_case;
  (void)find_next;
}
void pb_engine_tab_stop_find(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_mouse_move(pb_engine_tab *tab, int x, int y, int leave) {
  (void)tab;
  (void)x;
  (void)y;
  (void)leave;
}
void pb_engine_tab_mouse_button(pb_engine_tab *tab, int x, int y, int button,
                                int mouse_up, int click_count) {
  (void)tab;
  (void)x;
  (void)y;
  (void)button;
  (void)mouse_up;
  (void)click_count;
}
void pb_engine_tab_mouse_wheel(pb_engine_tab *tab, int x, int y, int dx, int dy) {
  (void)tab;
  (void)x;
  (void)y;
  (void)dx;
  (void)dy;
}
void pb_engine_tab_key(pb_engine_tab *tab, int windows_vk, uint32_t mods,
                       int is_down) {
  (void)tab;
  (void)windows_vk;
  (void)mods;
  (void)is_down;
}
void pb_engine_tab_char(pb_engine_tab *tab, uint32_t codepoint) {
  (void)tab;
  (void)codepoint;
}
int pb_engine_tab_poll(pb_engine_tab *tab, pb_engine_tab_state *out_state) {
  (void)tab;
  (void)out_state;
  return 0;
}
int pb_engine_tab_copy_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                            size_t dst_bytes, int *out_w, int *out_h,
                            uint64_t *out_rev) {
  (void)tab;
  (void)dst_rgba;
  (void)dst_bytes;
  (void)out_w;
  (void)out_h;
  (void)out_rev;
  return 0;
}
int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                                    size_t dst_bytes, int *out_w, int *out_h,
                                    uint64_t *out_rev) {
  (void)tab;
  (void)dst_rgba;
  (void)dst_bytes;
  (void)out_w;
  (void)out_h;
  (void)out_rev;
  return 0;
}
void pb_engine_tab_set_app_id(pb_engine_tab *tab, uint64_t app_tab_id) {
  (void)tab;
  (void)app_tab_id;
}
int pb_engine_ext_install(const char *source_path, char *out_uuid,
                          size_t uuid_cap, char *out_err, size_t err_cap) {
  (void)source_path;
  if (out_uuid && uuid_cap > 0) out_uuid[0] = '\0';
  if (out_err && err_cap > 0) out_err[0] = '\0';
  return 0;
}
int pb_engine_ext_set_enabled(const char *uuid, int enabled) {
  (void)uuid;
  (void)enabled;
  return 0;
}
int pb_engine_ext_remove(const char *uuid) {
  (void)uuid;
  return 0;
}
int pb_engine_ext_list(pb_engine_ext_info *out_items, int max_count) {
  (void)out_items;
  (void)max_count;
  return 0;
}
int pb_engine_ext_copy_icon_rgba(const char *uuid, uint8_t *dst_rgba,
                                 size_t dst_bytes, int *out_w, int *out_h,
                                 uint64_t *out_rev) {
  (void)uuid;
  (void)dst_rgba;
  (void)dst_bytes;
  (void)out_w;
  (void)out_h;
  (void)out_rev;
  return 0;
}
int pb_engine_ext_list_menus(pb_engine_ext_menu_item *out_items,
                             int max_count) {
  (void)out_items;
  (void)max_count;
  return 0;
}
void pb_engine_ext_click_menu(const char *uuid, const char *menu_id,
                              uint64_t tab_id, const char *page_url,
                              const char *link_url, const char *selection) {
  (void)uuid;
  (void)menu_id;
  (void)tab_id;
  (void)page_url;
  (void)link_url;
  (void)selection;
}
void pb_engine_ext_sync_tabs(const char *tabs_json) { (void)tabs_json; }
void pb_engine_ext_sync_bookmarks(const char *bookmarks_json) {
  (void)bookmarks_json;
}
void pb_engine_ext_sync_history(const char *history_json) {
  (void)history_json;
}
int pb_engine_ext_poll_action(char *out_json, size_t cap) {
  if (out_json && cap > 0) out_json[0] = '\0';
  return 0;
}
void pb_engine_ext_trigger_action(const char *uuid, uint64_t active_tab_id) {
  (void)uuid;
  (void)active_tab_id;
}
int pb_engine_ext_popup_open(const char *uuid, int width, int height) {
  (void)uuid;
  (void)width;
  (void)height;
  return 0;
}
void pb_engine_ext_popup_close(void) {}
int pb_engine_ext_popup_poll(int *out_w, int *out_h, uint64_t *out_rev) {
  (void)out_w;
  (void)out_h;
  (void)out_rev;
  return 0;
}
int pb_engine_ext_popup_copy_rgba(uint8_t *dst_rgba, size_t dst_bytes,
                                  int *out_w, int *out_h, uint64_t *out_rev) {
  (void)dst_rgba;
  (void)dst_bytes;
  (void)out_w;
  (void)out_h;
  (void)out_rev;
  return 0;
}
void pb_engine_ext_popup_mouse_move(int x, int y, int leave) {
  (void)x;
  (void)y;
  (void)leave;
}
void pb_engine_ext_popup_mouse_button(int x, int y, int button, int mouse_up,
                                      int click_count) {
  (void)x;
  (void)y;
  (void)button;
  (void)mouse_up;
  (void)click_count;
}
void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy) {
  (void)x;
  (void)y;
  (void)dx;
  (void)dy;
}
void pb_engine_ext_popup_key(int windows_vk, uint32_t mods, int is_down) {
  (void)windows_vk;
  (void)mods;
  (void)is_down;
}
void pb_engine_ext_popup_char(uint32_t codepoint) { (void)codepoint; }
