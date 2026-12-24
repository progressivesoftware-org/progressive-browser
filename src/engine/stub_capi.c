// SPDX-License-Identifier: AGPL-3.0-only
// stub_capi.c: no-op engine backend used when building without Chromium/CEF.
#include "pb_engine_capi.h"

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

int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count) {
  (void)out_items;
  (void)max_count;
  return 0;
}
void pb_engine_apply_policy(const pb_engine_policy *policy) { (void)policy; }
void pb_engine_clear_cookies(const char *container_key) { (void)container_key; }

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
