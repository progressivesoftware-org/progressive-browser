// SPDX-License-Identifier: AGPL-3.0-only
// content_capi.c: pure-C11 dynamic loader bridge for Progressive Browser's
// direct Chromium //content/ shared library (libpb_content.so) on Desktop Linux
// and Android. Supports full, trimmed, and hardened-no-jit Chromium profiles
// with zero C++ ABI coupling and clean diagnostics if the module is absent.
#define _POSIX_C_SOURCE 200809L

#include "pb_engine_capi.h"
#include "pb_features.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PB_CHROMIUM_PROFILE
#define PB_CHROMIUM_PROFILE "trimmed"
#endif

#if defined(__ANDROID__)
// Provided by the Android runtime (pb_android_runtime): the process JavaVM so a
// dlopen()'d engine library can run its JNI_OnLoad registration, exactly as
// System.loadLibrary() would have done.
extern void *pb_android_java_vm(void);
#endif

typedef struct pb_content_api {
  void *dl;
  int (*preinit)(int, char **);
  int (*init)(int, char **, int, const char *);
  int (*is_persistent)(void);
  void (*shutdown)(void);
  void (*pump)(void);
  int (*is_live)(void);
  const char *(*backend_name)(void);
  void (*get_caps)(pb_engine_caps *);
  int (*poll_downloads)(pb_engine_download_info *, int);
  void (*apply_policy)(const pb_engine_policy *);
  void (*clear_cookies)(const char *);
  void (*clear_cache)(void);
  void (*rotate_fingerprint_seed)(void);
  int (*reload_filters)(const char *);
  int (*filter_rule_count)(void);
  pb_engine_tab *(*tab_create)(const char *, int, int, const char *);
  void (*tab_destroy)(pb_engine_tab *);
  void (*tab_resize)(pb_engine_tab *, int, int);
  void (*tab_set_background)(pb_engine_tab *, int, int);
  void (*tab_load_url)(pb_engine_tab *, const char *);
  void (*tab_go_back)(pb_engine_tab *);
  void (*tab_go_forward)(pb_engine_tab *);
  void (*tab_reload)(pb_engine_tab *);
  void (*tab_stop_load)(pb_engine_tab *);
  void (*tab_copy)(pb_engine_tab *);
  void (*tab_paste)(pb_engine_tab *);
  void (*tab_select_all)(pb_engine_tab *);
  void (*tab_set_zoom)(pb_engine_tab *, int);
  void (*tab_find)(pb_engine_tab *, const char *, int, int, int);
  void (*tab_stop_find)(pb_engine_tab *);
  void (*tab_mouse_move)(pb_engine_tab *, int, int, int);
  void (*tab_mouse_button)(pb_engine_tab *, int, int, int, int, int);
  void (*tab_mouse_wheel)(pb_engine_tab *, int, int, int, int);
  void (*tab_key)(pb_engine_tab *, int, uint32_t, int);
  void (*tab_char)(pb_engine_tab *, uint32_t);
  int (*tab_poll)(pb_engine_tab *, pb_engine_tab_state *);
  int (*tab_copy_rgba)(pb_engine_tab *, uint8_t *, size_t, int *, int *, uint64_t *);
  int (*tab_copy_favicon)(pb_engine_tab *, uint8_t *, size_t, int *, int *, uint64_t *);
  void (*tab_set_app_id)(pb_engine_tab *, uint64_t);
  // Optional Stage 2 PB-GeckoExt symbols exported by newer libpb_content.so.
  int (*ext_install)(const char *, char *, size_t, char *, size_t);
  int (*ext_set_enabled)(const char *, int);
  int (*ext_remove)(const char *);
  int (*ext_list)(pb_engine_ext_info *, int);
  int (*ext_copy_icon_rgba)(const char *, uint8_t *, size_t, int *, int *, uint64_t *);
  int (*ext_list_menus)(pb_engine_ext_menu_item *, int);
  void (*ext_click_menu)(const char *, const char *, uint64_t, const char *, const char *, const char *);
  void (*ext_sync_tabs)(const char *);
  void (*ext_sync_bookmarks)(const char *);
  void (*ext_sync_history)(const char *);
  int (*ext_poll_action)(char *, size_t);
  void (*ext_trigger_action)(const char *, uint64_t);
  int (*ext_popup_open)(const char *, int, int);
  void (*ext_popup_close)(void);
  int (*ext_popup_poll)(int *, int *, uint64_t *);
  int (*ext_popup_copy_rgba)(uint8_t *, size_t, int *, int *, uint64_t *);
  void (*ext_popup_mouse_move)(int, int, int);
  void (*ext_popup_mouse_button)(int, int, int, int, int);
  void (*ext_popup_mouse_wheel)(int, int, int, int);
  void (*ext_popup_key)(int, uint32_t, int);
  void (*ext_popup_char)(uint32_t);
} pb_content_api;

static pb_content_api g_api;
static int g_tried_load = 0;

static void *pb_load_sym(void *dl, const char *name) {
  return dl ? dlsym(dl, name) : NULL;
}

static void pb_content_ensure_loaded(void) {
  if (g_tried_load)
    return;
  g_tried_load = 1;
  memset(&g_api, 0, sizeof(g_api));

  const char *env_path = getenv("PB_CONTENT_LIB");
  char exe_sibling[4096];
  exe_sibling[0] = '\0';
#if !defined(__ANDROID__)
  ssize_t exe_len = readlink("/proc/self/exe", exe_sibling, sizeof(exe_sibling) - 1);
  if (exe_len > 0) {
    exe_sibling[exe_len] = '\0';
    char *slash = strrchr(exe_sibling, '/');
    if (slash) {
      size_t dir_len = (size_t)(slash - exe_sibling + 1);
      const char *lib_name = "libpb_content.so";
      if (dir_len + strlen(lib_name) < sizeof(exe_sibling)) {
        strcpy(slash + 1, lib_name);
      } else {
        exe_sibling[0] = '\0';
      }
    } else {
      exe_sibling[0] = '\0';
    }
  }
#endif
  const char *candidates[4] = {
      env_path, exe_sibling[0] ? exe_sibling : NULL, "libpb_content.so",
      "./libpb_content.so"};
  void *dl = NULL;
  for (int i = 0; i < 4; ++i) {
    if (!candidates[i] || candidates[i][0] == '\0')
      continue;
    dl = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
    if (dl)
      break;
  }
  if (!dl) {
    fprintf(stderr, "[pb-content] libpb_content.so not found (%s)\n",
            dlerror() ? dlerror() : "missing");
    return;
  }

#if defined(__ANDROID__)
  // Android only invokes JNI_OnLoad for System.loadLibrary()'d libraries; run it
  // manually so jni_zero registrations and the JavaVM binding are installed.
  void *jni_on_load = dlsym(dl, "JNI_OnLoad");
  void *vm = pb_android_java_vm();
  if (jni_on_load && vm) {
    int (*on_load)(void *, void *) = NULL;
    memcpy(&on_load, &jni_on_load, sizeof(on_load));
    (void)on_load(vm, NULL);
  }
#endif

  g_api.dl = dl;
#define PB_LOAD(field, symname) \
  do { \
    void *s_ = pb_load_sym(dl, (symname)); \
    memcpy(&g_api.field, &s_, sizeof(s_)); \
  } while (0)
  PB_LOAD(preinit, "pb_engine_preinit");
  PB_LOAD(init, "pb_engine_init");
  PB_LOAD(is_persistent, "pb_engine_is_persistent");
  PB_LOAD(shutdown, "pb_engine_shutdown");
  PB_LOAD(pump, "pb_engine_pump");
  PB_LOAD(is_live, "pb_engine_is_live");
  PB_LOAD(backend_name, "pb_engine_backend_name");
  PB_LOAD(get_caps, "pb_engine_get_caps");
  PB_LOAD(poll_downloads, "pb_engine_poll_downloads");
  PB_LOAD(apply_policy, "pb_engine_apply_policy");
  PB_LOAD(clear_cookies, "pb_engine_clear_cookies");
  PB_LOAD(clear_cache, "pb_engine_clear_cache");
  PB_LOAD(rotate_fingerprint_seed, "pb_engine_rotate_fingerprint_seed");
  PB_LOAD(reload_filters, "pb_engine_reload_filters");
  PB_LOAD(filter_rule_count, "pb_engine_filter_rule_count");
  PB_LOAD(tab_create, "pb_engine_tab_create");
  PB_LOAD(tab_destroy, "pb_engine_tab_destroy");
  PB_LOAD(tab_resize, "pb_engine_tab_resize");
  PB_LOAD(tab_set_background, "pb_engine_tab_set_background");
  PB_LOAD(tab_load_url, "pb_engine_tab_load_url");
  PB_LOAD(tab_go_back, "pb_engine_tab_go_back");
  PB_LOAD(tab_go_forward, "pb_engine_tab_go_forward");
  PB_LOAD(tab_reload, "pb_engine_tab_reload");
  PB_LOAD(tab_stop_load, "pb_engine_tab_stop_load");
  PB_LOAD(tab_copy, "pb_engine_tab_copy");
  PB_LOAD(tab_paste, "pb_engine_tab_paste");
  PB_LOAD(tab_select_all, "pb_engine_tab_select_all");
  PB_LOAD(tab_set_zoom, "pb_engine_tab_set_zoom");
  PB_LOAD(tab_find, "pb_engine_tab_find");
  PB_LOAD(tab_stop_find, "pb_engine_tab_stop_find");
  PB_LOAD(tab_mouse_move, "pb_engine_tab_mouse_move");
  PB_LOAD(tab_mouse_button, "pb_engine_tab_mouse_button");
  PB_LOAD(tab_mouse_wheel, "pb_engine_tab_mouse_wheel");
  PB_LOAD(tab_key, "pb_engine_tab_key");
  PB_LOAD(tab_char, "pb_engine_tab_char");
  PB_LOAD(tab_poll, "pb_engine_tab_poll");
  PB_LOAD(tab_copy_rgba, "pb_engine_tab_copy_rgba");
  PB_LOAD(tab_copy_favicon, "pb_engine_tab_copy_favicon_rgba");
  if (!g_api.tab_copy_favicon) PB_LOAD(tab_copy_favicon, "pb_engine_tab_copy_favicon");
  PB_LOAD(tab_set_app_id, "pb_engine_tab_set_app_id");
  PB_LOAD(ext_install, "pb_engine_ext_install");
  PB_LOAD(ext_set_enabled, "pb_engine_ext_set_enabled");
  PB_LOAD(ext_remove, "pb_engine_ext_remove");
  PB_LOAD(ext_list, "pb_engine_ext_list");
  PB_LOAD(ext_copy_icon_rgba, "pb_engine_ext_copy_icon_rgba");
  PB_LOAD(ext_list_menus, "pb_engine_ext_list_menus");
  PB_LOAD(ext_click_menu, "pb_engine_ext_click_menu");
  PB_LOAD(ext_sync_tabs, "pb_engine_ext_sync_tabs");
  PB_LOAD(ext_sync_bookmarks, "pb_engine_ext_sync_bookmarks");
  PB_LOAD(ext_sync_history, "pb_engine_ext_sync_history");
  PB_LOAD(ext_poll_action, "pb_engine_ext_poll_action");
  PB_LOAD(ext_trigger_action, "pb_engine_ext_trigger_action");
  PB_LOAD(ext_popup_open, "pb_engine_ext_popup_open");
  PB_LOAD(ext_popup_close, "pb_engine_ext_popup_close");
  PB_LOAD(ext_popup_poll, "pb_engine_ext_popup_poll");
  PB_LOAD(ext_popup_copy_rgba, "pb_engine_ext_popup_copy_rgba");
  PB_LOAD(ext_popup_mouse_move, "pb_engine_ext_popup_mouse_move");
  PB_LOAD(ext_popup_mouse_button, "pb_engine_ext_popup_mouse_button");
  PB_LOAD(ext_popup_mouse_wheel, "pb_engine_ext_popup_mouse_wheel");
  PB_LOAD(ext_popup_key, "pb_engine_ext_popup_key");
  PB_LOAD(ext_popup_char, "pb_engine_ext_popup_char");
#undef PB_LOAD

  if (!g_api.init || !g_api.tab_create || !g_api.tab_poll) {
    fprintf(stderr, "[pb-content] libpb_content.so missing required ABI symbols\n");
    dlclose(dl);
    memset(&g_api, 0, sizeof(g_api));
  }
}

int pb_engine_preinit(int argc, char **argv) {
  pb_content_ensure_loaded();
  return g_api.preinit ? g_api.preinit(argc, argv) : -1;
}

int pb_engine_init(int argc, char **argv, int software_rendering,
                   const char *profile_dir) {
  pb_content_ensure_loaded();
  return g_api.init ? g_api.init(argc, argv, software_rendering, profile_dir) : 0;
}

int pb_engine_is_persistent(void) {
  return g_api.is_persistent ? g_api.is_persistent() : 0;
}

void pb_engine_shutdown(void) {
  if (g_api.shutdown)
    g_api.shutdown();
}

void pb_engine_pump(void) {
  if (g_api.pump)
    g_api.pump();
}

int pb_engine_is_live(void) {
  return g_api.is_live ? g_api.is_live() : 0;
}

const char *pb_engine_backend_name(void) {
  pb_content_ensure_loaded();
  if (g_api.backend_name)
    return g_api.backend_name();
  return "pb-content (" PB_CHROMIUM_PROFILE ", module not loaded)";
}

void pb_engine_get_caps(pb_engine_caps *out_caps) {
  if (!out_caps)
    return;
  pb_content_ensure_loaded();
  if (g_api.get_caps) {
    g_api.get_caps(out_caps);
    return;
  }
  memset(out_caps, 0, sizeof(*out_caps));
#if defined(__ANDROID__)
  out_caps->flags |= PB_CAP_ANDROID_TARGET;
#endif
  snprintf(out_caps->engine_id, sizeof(out_caps->engine_id),
           "pb-content-%s", PB_CHROMIUM_PROFILE);
  snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
           "Awaiting libpb_content.so");
  snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend), "None");
}

int pb_engine_poll_downloads(pb_engine_download_info *out, int max_count) {
  return g_api.poll_downloads ? g_api.poll_downloads(out, max_count) : 0;
}

void pb_engine_apply_policy(const pb_engine_policy *policy) {
  if (g_api.apply_policy) g_api.apply_policy(policy);
}

void pb_engine_clear_cookies(const char *container_key) {
  if (g_api.clear_cookies) g_api.clear_cookies(container_key);
}

void pb_engine_clear_cache(void) {
  if (g_api.clear_cache) g_api.clear_cache();
}

void pb_engine_rotate_fingerprint_seed(void) {
  if (g_api.rotate_fingerprint_seed) g_api.rotate_fingerprint_seed();
}

int pb_engine_reload_filters(const char *filters_dir) {
  return g_api.reload_filters ? g_api.reload_filters(filters_dir) : 0;
}

int pb_engine_filter_rule_count(void) {
  return g_api.filter_rule_count ? g_api.filter_rule_count() : 0;
}

pb_engine_tab *pb_engine_tab_create(const char *url, int w, int h, const char *ck) {
  return g_api.tab_create ? g_api.tab_create(url, w, h, ck) : NULL;
}
void pb_engine_tab_destroy(pb_engine_tab *t) { if (g_api.tab_destroy) g_api.tab_destroy(t); }
void pb_engine_tab_resize(pb_engine_tab *t, int w, int h) { if (g_api.tab_resize) g_api.tab_resize(t, w, h); }
void pb_engine_tab_set_background(pb_engine_tab *t, int hidden, int freeze) {
  if (g_api.tab_set_background) g_api.tab_set_background(t, hidden, freeze);
}
void pb_engine_tab_load_url(pb_engine_tab *t, const char *u) { if (g_api.tab_load_url) g_api.tab_load_url(t, u); }
void pb_engine_tab_go_back(pb_engine_tab *t) { if (g_api.tab_go_back) g_api.tab_go_back(t); }
void pb_engine_tab_go_forward(pb_engine_tab *t) { if (g_api.tab_go_forward) g_api.tab_go_forward(t); }
void pb_engine_tab_reload(pb_engine_tab *t) { if (g_api.tab_reload) g_api.tab_reload(t); }
void pb_engine_tab_stop_load(pb_engine_tab *t) { if (g_api.tab_stop_load) g_api.tab_stop_load(t); }
void pb_engine_tab_copy(pb_engine_tab *t) { if (g_api.tab_copy) g_api.tab_copy(t); }
void pb_engine_tab_paste(pb_engine_tab *t) { if (g_api.tab_paste) g_api.tab_paste(t); }
void pb_engine_tab_select_all(pb_engine_tab *t) { if (g_api.tab_select_all) g_api.tab_select_all(t); }
void pb_engine_tab_set_zoom(pb_engine_tab *t, int z) { if (g_api.tab_set_zoom) g_api.tab_set_zoom(t, z); }
void pb_engine_tab_find(pb_engine_tab *t, const char *q, int f, int m, int n) { if (g_api.tab_find) g_api.tab_find(t, q, f, m, n); }
void pb_engine_tab_stop_find(pb_engine_tab *t) { if (g_api.tab_stop_find) g_api.tab_stop_find(t); }
void pb_engine_tab_mouse_move(pb_engine_tab *t, int x, int y, int l) { if (g_api.tab_mouse_move) g_api.tab_mouse_move(t, x, y, l); }
void pb_engine_tab_mouse_button(pb_engine_tab *t, int x, int y, int b, int u, int c) { if (g_api.tab_mouse_button) g_api.tab_mouse_button(t, x, y, b, u, c); }
void pb_engine_tab_mouse_wheel(pb_engine_tab *t, int x, int y, int dx, int dy) { if (g_api.tab_mouse_wheel) g_api.tab_mouse_wheel(t, x, y, dx, dy); }
void pb_engine_tab_key(pb_engine_tab *t, int vk, uint32_t m, int d) { if (g_api.tab_key) g_api.tab_key(t, vk, m, d); }
void pb_engine_tab_char(pb_engine_tab *t, uint32_t cp) { if (g_api.tab_char) g_api.tab_char(t, cp); }
int pb_engine_tab_poll(pb_engine_tab *t, pb_engine_tab_state *s) { return g_api.tab_poll ? g_api.tab_poll(t, s) : 0; }
int pb_engine_tab_copy_rgba(pb_engine_tab *t, uint8_t *d, size_t c, int *w, int *h, uint64_t *r) { return g_api.tab_copy_rgba ? g_api.tab_copy_rgba(t, d, c, w, h, r) : 0; }
int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *t, uint8_t *d, size_t c, int *w, int *h, uint64_t *r) { return g_api.tab_copy_favicon ? g_api.tab_copy_favicon(t, d, c, w, h, r) : 0; }
void pb_engine_tab_set_app_id(pb_engine_tab *t, uint64_t id) { if (g_api.tab_set_app_id) g_api.tab_set_app_id(t, id); }

// Stage 2 PB-GeckoExt forwarding into libpb_content.so (graceful fallback if an
// older libpb_content.so binary is loaded).
int pb_engine_ext_install(const char *p, char *u, size_t uc, char *e, size_t ec) {
  if (g_api.ext_install) return g_api.ext_install(p, u, uc, e, ec);
  if (u && uc) u[0] = '\0';
  if (e && ec) snprintf(e, ec, "libpb_content.so does not export PB-GeckoExt symbols");
  return 0;
}
int pb_engine_ext_set_enabled(const char *u, int en) {
  return g_api.ext_set_enabled ? g_api.ext_set_enabled(u, en) : 0;
}
int pb_engine_ext_remove(const char *u) {
  return g_api.ext_remove ? g_api.ext_remove(u) : 0;
}
int pb_engine_ext_list(pb_engine_ext_info *o, int m) {
  return g_api.ext_list ? g_api.ext_list(o, m) : 0;
}
int pb_engine_ext_copy_icon_rgba(const char *u, uint8_t *d, size_t c, int *w, int *h, uint64_t *r) {
  return g_api.ext_copy_icon_rgba ? g_api.ext_copy_icon_rgba(u, d, c, w, h, r) : 0;
}
int pb_engine_ext_list_menus(pb_engine_ext_menu_item *o, int m) {
  return g_api.ext_list_menus ? g_api.ext_list_menus(o, m) : 0;
}
void pb_engine_ext_click_menu(const char *u, const char *m, uint64_t t, const char *p, const char *l, const char *s) {
  if (g_api.ext_click_menu) g_api.ext_click_menu(u, m, t, p, l, s);
}
void pb_engine_ext_sync_tabs(const char *j) { if (g_api.ext_sync_tabs) g_api.ext_sync_tabs(j); }
void pb_engine_ext_sync_bookmarks(const char *j) { if (g_api.ext_sync_bookmarks) g_api.ext_sync_bookmarks(j); }
void pb_engine_ext_sync_history(const char *j) { if (g_api.ext_sync_history) g_api.ext_sync_history(j); }
int pb_engine_ext_poll_action(char *o, size_t c) {
  if (g_api.ext_poll_action) return g_api.ext_poll_action(o, c);
  if (o && c) o[0] = '\0';
  return 0;
}
void pb_engine_ext_trigger_action(const char *u, uint64_t t) {
  if (g_api.ext_trigger_action) g_api.ext_trigger_action(u, t);
}
int pb_engine_ext_popup_open(const char *u, int w, int h) {
  return g_api.ext_popup_open ? g_api.ext_popup_open(u, w, h) : 0;
}
void pb_engine_ext_popup_close(void) { if (g_api.ext_popup_close) g_api.ext_popup_close(); }
int pb_engine_ext_popup_poll(int *w, int *h, uint64_t *r) {
  return g_api.ext_popup_poll ? g_api.ext_popup_poll(w, h, r) : 0;
}
int pb_engine_ext_popup_copy_rgba(uint8_t *d, size_t c, int *w, int *h, uint64_t *r) {
  return g_api.ext_popup_copy_rgba ? g_api.ext_popup_copy_rgba(d, c, w, h, r) : 0;
}
void pb_engine_ext_popup_mouse_move(int x, int y, int l) {
  if (g_api.ext_popup_mouse_move) g_api.ext_popup_mouse_move(x, y, l);
}
void pb_engine_ext_popup_mouse_button(int x, int y, int b, int u, int c) {
  if (g_api.ext_popup_mouse_button) g_api.ext_popup_mouse_button(x, y, b, u, c);
}
void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy) {
  if (g_api.ext_popup_mouse_wheel) g_api.ext_popup_mouse_wheel(x, y, dx, dy);
}
void pb_engine_ext_popup_key(int vk, uint32_t m, int d) {
  if (g_api.ext_popup_key) g_api.ext_popup_key(vk, m, d);
}
void pb_engine_ext_popup_char(uint32_t cp) {
  if (g_api.ext_popup_char) g_api.ext_popup_char(cp);
}
