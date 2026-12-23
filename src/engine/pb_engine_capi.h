// SPDX-License-Identifier: AGPL-3.0-only
// pb_engine_capi.h: narrow C ABI separating the C++26/skiff UI shell from the
// Chromium engine backend (CEF OSR in Stage 1a, custom ungoogled content/ in
// Stage 1b). Keeping this boundary pure C avoids any libc++/libstdc++ ABI
// collision with upstream Chromium/CEF binaries.
#ifndef PB_ENGINE_CAPI_H
#define PB_ENGINE_CAPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pb_engine_tab pb_engine_tab;

typedef struct pb_engine_tab_state {
  uint64_t frame_rev;
  int width;
  int height;
  int loading;
  int can_go_back;
  int can_go_forward;
  int find_count;
  int find_active;
  int cursor_type;
  uint64_t favicon_rev;
  int favicon_w;
  int favicon_h;
  uint64_t context_menu_rev;
  int ctx_x;
  int ctx_y;
  int ctx_is_editable;
  int ctx_has_selection;
  uint64_t popup_rev;
  char title[512];
  char url[2048];
  char status[512];
  char ctx_link_url[2048];
  char ctx_selection[512];
  char popup_url[2048];
} pb_engine_tab_state;

typedef struct pb_engine_download_info {
  uint32_t id;
  int percent;
  int in_progress;
  int complete;
  int canceled;
  int64_t received_bytes;
  int64_t total_bytes;
  char filename[256];
  char full_path[1024];
  char url[2048];
} pb_engine_download_info;

// Must be called at the very start of main() before SDL3/Skia initialization.
// Returns >= 0 if this invocation was a Chromium helper subprocess that has
// finished executing, or -1 to continue launching the browser process.
int pb_engine_preinit(int argc, char **argv);

// Initializes the browser engine process. When profile_dir is non-empty,
// Chromium persists cookies, storage, and cache under <profile_dir>/engine;
// when NULL or empty, the engine runs with an ephemeral RAM-only cache.
// Returns 1 on success, 0 on fallback.
int pb_engine_init(int argc, char **argv, int software_rendering,
                   const char *profile_dir);

// Returns 1 when the engine is running with persistent on-disk profile storage.
int pb_engine_is_persistent(void);

// Shuts down the engine cleanly before process exit.
void pb_engine_shutdown(void);

// Pumps one slice of the engine's message loop on the UI thread.
void pb_engine_pump(void);

// Returns 1 when backed by a live Chromium engine, 0 for stub mode.
int pb_engine_is_live(void);

// Human-readable backend identifier.
const char *pb_engine_backend_name(void);

// Copies up to max_count recent downloads into out_items; returns count copied.
int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count);

// Tab lifecycle and navigation.
// container_key ("", "none", "personal", "work", "banking", "shopping") selects
// an isolated Chromium request context (separate cookies, cache, localStorage).
pb_engine_tab *pb_engine_tab_create(const char *url, int width, int height,
                                    const char *container_key);
void pb_engine_tab_destroy(pb_engine_tab *tab);
void pb_engine_tab_resize(pb_engine_tab *tab, int width, int height);
void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url);
void pb_engine_tab_go_back(pb_engine_tab *tab);
void pb_engine_tab_go_forward(pb_engine_tab *tab);
void pb_engine_tab_reload(pb_engine_tab *tab);
void pb_engine_tab_stop_load(pb_engine_tab *tab);
void pb_engine_tab_copy(pb_engine_tab *tab);
void pb_engine_tab_paste(pb_engine_tab *tab);
void pb_engine_tab_select_all(pb_engine_tab *tab);
void pb_engine_tab_set_zoom(pb_engine_tab *tab, int zoom_percent);
void pb_engine_tab_find(pb_engine_tab *tab, const char *query, int forward,
                        int match_case, int find_next);
void pb_engine_tab_stop_find(pb_engine_tab *tab);

// Viewport input forwarding (viewport-local DIP coordinates).
void pb_engine_tab_mouse_move(pb_engine_tab *tab, int x, int y, int leave);
void pb_engine_tab_mouse_button(pb_engine_tab *tab, int x, int y, int button,
                                int mouse_up, int click_count);
void pb_engine_tab_mouse_wheel(pb_engine_tab *tab, int x, int y, int dx, int dy);
void pb_engine_tab_key(pb_engine_tab *tab, int windows_vk, uint32_t mods,
                       int is_down);
void pb_engine_tab_char(pb_engine_tab *tab, uint32_t codepoint);

// Reads metadata and frame revision snapshot; returns 1 if valid.
int pb_engine_tab_poll(pb_engine_tab *tab, pb_engine_tab_state *out_state);

// Copies the latest RGBA8888 pixel frame into caller buffer.
// Returns 1 if copied, 0 if no frame yet or buffer too small.
int pb_engine_tab_copy_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                            size_t dst_bytes, int *out_w, int *out_h,
                            uint64_t *out_rev);

// Copies the latest decoded tab favicon (RGBA8888 unpremul) into caller buffer.
// Returns 1 if copied, 0 if no favicon yet or buffer too small.
int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                                    size_t dst_bytes, int *out_w, int *out_h,
                                    uint64_t *out_rev);

#ifdef __cplusplus
}
#endif

#endif // PB_ENGINE_CAPI_H
