// SPDX-License-Identifier: AGPL-3.0-only
// pb_ext_store.h: pure-C11 Firefox WebExtension registry, per-extension
// storage.json persistence (storage.local / storage.sync), JSON builder,
// webRequest hook registry, and browser UI action queue.
#ifndef PB_EXT_STORE_H
#define PB_EXT_STORE_H

#include "pb_engine_capi.h"
#include "pb_ext_manifest.h"
#include "pb_zip.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Critique #84: generous WebExtension limits for real privacy extensions
// (uBlock Origin, Decentraleyes, LibRedirect, Privacy Badger) without MV3 caps.
#define PB_EXT_MAX_LOADED 32
#define PB_EXT_MAX_WR_HOOKS 64
#define PB_EXT_MAX_WR_PATTERNS 32
#define PB_EXT_MAX_UI_ACTIONS 128
#define PB_EXT_MAX_MENUS 64
#define PB_EXT_MAX_DYN_CS 64

typedef struct pb_ext_wr_hook {
  char event_name[32]; // onBeforeRequest, onBeforeSendHeaders, onHeadersReceived, onCompleted, onErrorOccurred
  int blocking;
  char patterns[PB_EXT_MAX_WR_PATTERNS][256];
  int pattern_count;
  char types[12][32];
  int type_count;
} pb_ext_wr_hook;

typedef struct pb_ext_menu_record {
  char id[128];
  char title[256];
  char contexts[128]; // comma-separated: "all", "page", "link", "selection", "editable", "image"
  int enabled;
  int visible;
} pb_ext_menu_record;

typedef struct pb_ext_dyn_cs {
  char id[128];
  char matches[8][256];
  int match_count;
  char exclude_matches[4][256];
  int exclude_count;
  char js_files[4][256];
  int js_file_count;
  char css_files[4][256];
  int css_file_count;
  char *js_code;  // optional inline code from browser.contentScripts.register
  char *css_code; // optional inline CSS
  int run_at;     // 0=document_idle, 1=document_end, 2=document_start
  int all_frames;
} pb_ext_dyn_cs;

typedef struct pb_ext_record {
  pb_ext_manifest manifest;
  char cs_token[33]; // 128-bit hex capability token for content scripts
  int enabled;
  int bg_running;
  int blocked_count;
  int filter_count;
  char badge_text[32];
  char badge_color[32];
  char action_title_override[256];
  char action_popup_override[256];
  char action_icon_override[256];
  uint8_t *icon_rgba;
  int icon_w;
  int icon_h;
  uint64_t icon_rev;
  pb_ext_wr_hook wr_hooks[PB_EXT_MAX_WR_HOOKS];
  int wr_hook_count;
  pb_ext_menu_record menus[PB_EXT_MAX_MENUS];
  int menu_count;
  pb_ext_dyn_cs dyn_cs[PB_EXT_MAX_DYN_CS];
  int dyn_cs_count;
  void *bg_host; // opaque pointer to CEF background host struct (managed by cef_capi.c)
} pb_ext_record;

static inline void pb_ext_record_free_dyn_locked(pb_ext_record *r) {
  if (!r)
    return;
  for (int i = 0; i < r->dyn_cs_count; ++i) {
    free(r->dyn_cs[i].js_code);
    free(r->dyn_cs[i].css_code);
    r->dyn_cs[i].js_code = NULL;
    r->dyn_cs[i].css_code = NULL;
  }
  r->dyn_cs_count = 0;
}

static inline void pb_ext_record_load_icon_locked(pb_ext_record *r,
                                                  const char *rel_override) {
  if (!r)
    return;
  const char *rel = (rel_override && rel_override[0])
                        ? rel_override
                        : (r->action_icon_override[0]
                               ? r->action_icon_override
                               : (r->manifest.action_icon[0]
                                      ? r->manifest.action_icon
                                      : r->manifest.icon_path));
  if (!rel || rel[0] == '\0')
    return;
  const char *clean = rel[0] == '/' ? (rel + 1) : rel;
  if (!pb_zip_is_safe_relpath(clean))
    return;
  char full[PATH_MAX + 280];
  snprintf(full, sizeof(full), "%s/%s", r->manifest.dir, clean);
  uint8_t *rgba = NULL;
  int iw = 0, ih = 0;
  if (pb_png_decode_file_rgba(full, &rgba, &iw, &ih)) {
    free(r->icon_rgba);
    r->icon_rgba = rgba;
    r->icon_w = iw;
    r->icon_h = ih;
    r->icon_rev++;
  }
}

// ---- Dynamic string buffer for safe JSON serialization ---------------------

typedef struct pb_sbuf {
  char *data;
  size_t len;
  size_t cap;
} pb_sbuf;

static inline void pb_sbuf_init(pb_sbuf *sb, size_t initial_cap) {
  sb->cap = initial_cap > 64 ? initial_cap : 64;
  sb->len = 0;
  sb->data = (char *)malloc(sb->cap);
  if (sb->data)
    sb->data[0] = '\0';
}

static inline void pb_sbuf_free(pb_sbuf *sb) {
  free(sb->data);
  sb->data = NULL;
  sb->len = 0;
  sb->cap = 0;
}

static inline int pb_sbuf_reserve(pb_sbuf *sb, size_t extra) {
  if (!sb->data)
    return 0;
  if (sb->len + extra + 1 <= sb->cap)
    return 1;
  size_t ncap = sb->cap * 2;
  while (ncap < sb->len + extra + 1)
    ncap *= 2;
  char *nb = (char *)realloc(sb->data, ncap);
  if (!nb)
    return 0;
  sb->data = nb;
  sb->cap = ncap;
  return 1;
}

static inline void pb_sbuf_append_n(pb_sbuf *sb, const char *s, size_t n) {
  if (!s || n == 0 || !pb_sbuf_reserve(sb, n))
    return;
  memcpy(sb->data + sb->len, s, n);
  sb->len += n;
  sb->data[sb->len] = '\0';
}

static inline void pb_sbuf_append(pb_sbuf *sb, const char *s) {
  if (s)
    pb_sbuf_append_n(sb, s, strlen(s));
}

static inline void pb_sbuf_append_json_str(pb_sbuf *sb, const char *s) {
  pb_sbuf_append_n(sb, "\"", 1);
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
      unsigned char c = *p;
      if (c == '"') pb_sbuf_append_n(sb, "\\\"", 2);
      else if (c == '\\') pb_sbuf_append_n(sb, "\\\\", 2);
      else if (c == '\b') pb_sbuf_append_n(sb, "\\b", 2);
      else if (c == '\f') pb_sbuf_append_n(sb, "\\f", 2);
      else if (c == '\n') pb_sbuf_append_n(sb, "\\n", 2);
      else if (c == '\r') pb_sbuf_append_n(sb, "\\r", 2);
      else if (c == '\t') pb_sbuf_append_n(sb, "\\t", 2);
      else if (c < 0x20u) {
        char esc[8];
        snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
        pb_sbuf_append(sb, esc);
      } else {
        char ch = (char)c;
        pb_sbuf_append_n(sb, &ch, 1);
      }
    }
  }
  pb_sbuf_append_n(sb, "\"", 1);
}

static inline void pb_sbuf_append_json_val(pb_sbuf *sb, const pb_json *v) {
  if (!v || v->type == PB_J_NULL) {
    pb_sbuf_append(sb, "null");
  } else if (v->type == PB_J_BOOL) {
    pb_sbuf_append(sb, v->bval ? "true" : "false");
  } else if (v->type == PB_J_NUM) {
    char num[64];
    snprintf(num, sizeof(num), "%.15g", v->nval);
    pb_sbuf_append(sb, num);
  } else if (v->type == PB_J_STR) {
    pb_sbuf_append_json_str(sb, v->sval ? v->sval : "");
  } else if (v->type == PB_J_ARR) {
    pb_sbuf_append_n(sb, "[", 1);
    for (size_t i = 0; i < v->item_count; ++i) {
      if (i > 0)
        pb_sbuf_append_n(sb, ",", 1);
      pb_sbuf_append_json_val(sb, v->items[i]);
    }
    pb_sbuf_append_n(sb, "]", 1);
  } else if (v->type == PB_J_OBJ) {
    pb_sbuf_append_n(sb, "{", 1);
    for (size_t i = 0; i < v->kv_count; ++i) {
      if (i > 0)
        pb_sbuf_append_n(sb, ",", 1);
      pb_sbuf_append_json_str(sb, v->kvs[i].key);
      pb_sbuf_append_n(sb, ":", 1);
      pb_sbuf_append_json_val(sb, v->kvs[i].val);
    }
    pb_sbuf_append_n(sb, "}", 1);
  }
}

static inline void pb_ext_gen_token(char out[33]) {
  uint8_t raw[16];
  int fd = open("/dev/urandom", O_RDONLY);
  ssize_t got = (fd >= 0) ? read(fd, raw, sizeof(raw)) : -1;
  if (fd >= 0)
    close(fd);
  if (got != (ssize_t)sizeof(raw)) {
    uint64_t s = (uint64_t)time(NULL) ^ ((uint64_t)(uintptr_t)out * 0x9e3779b97f4a7c15ULL);
    for (int i = 0; i < 16; ++i) {
      s ^= s << 13; s ^= s >> 7; s ^= s << 17;
      raw[i] = (uint8_t)(s & 0xFFu);
    }
  }
  static const char hex[] = "0123456789abcdef";
  for (int i = 0; i < 16; ++i) {
    out[i * 2] = hex[(raw[i] >> 4) & 0xFu];
    out[i * 2 + 1] = hex[raw[i] & 0xFu];
  }
  out[32] = '\0';
}

static inline int pb_ext_write_atomic(const char *path, const char *data,
                                      size_t len) {
  char tmp[PATH_MAX + 16];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f)
    return 0;
  if (len > 0 && fwrite(data, 1, len, f) != len) {
    fclose(f);
    unlink(tmp);
    return 0;
  }
  fclose(f);
  if (rename(tmp, path) != 0) {
    unlink(tmp);
    return 0;
  }
  return 1;
}

// ---- Per-extension storage.json (storage.local & storage.sync) -------------

static inline char *pb_ext_storage_get_area_json(const char *ext_dir,
                                                 const char *area) {
  char spath[PATH_MAX];
  snprintf(spath, sizeof(spath), "%s/storage_%s.json", ext_dir,
           (area && strcmp(area, "sync") == 0) ? "sync" : "local");
  size_t len = 0;
  char *txt = pb_ext_read_file_text(spath, &len);
  if (!txt || len == 0) {
    free(txt);
    char *empty = (char *)malloc(3);
    if (empty)
      memcpy(empty, "{}", 3);
    return empty;
  }
  return txt;
}

static inline int pb_ext_storage_set_items(const char *ext_dir,
                                           const char *area,
                                           const pb_json *items_obj) {
  if (!ext_dir || !items_obj || items_obj->type != PB_J_OBJ)
    return 0;
  char spath[PATH_MAX];
  snprintf(spath, sizeof(spath), "%s/storage_%s.json", ext_dir,
           (area && strcmp(area, "sync") == 0) ? "sync" : "local");
  size_t cur_len = 0;
  char *cur_txt = pb_ext_read_file_text(spath, &cur_len);
  pb_json *cur = cur_txt ? pb_json_parse(cur_txt, cur_len) : NULL;
  free(cur_txt);

  pb_sbuf out;
  pb_sbuf_init(&out, 256);
  pb_sbuf_append_n(&out, "{", 1);
  int first = 1;
  // Emit existing keys not overwritten by items_obj.
  if (cur && cur->type == PB_J_OBJ) {
    for (size_t i = 0; i < cur->kv_count; ++i) {
      if (pb_json_get(items_obj, cur->kvs[i].key) != NULL)
        continue;
      if (!first)
        pb_sbuf_append_n(&out, ",", 1);
      first = 0;
      pb_sbuf_append_json_str(&out, cur->kvs[i].key);
      pb_sbuf_append_n(&out, ":", 1);
      pb_sbuf_append_json_val(&out, cur->kvs[i].val);
    }
  }
  // Emit new/updated keys.
  for (size_t i = 0; i < items_obj->kv_count; ++i) {
    if (!first)
      pb_sbuf_append_n(&out, ",", 1);
    first = 0;
    pb_sbuf_append_json_str(&out, items_obj->kvs[i].key);
    pb_sbuf_append_n(&out, ":", 1);
    pb_sbuf_append_json_val(&out, items_obj->kvs[i].val);
  }
  pb_sbuf_append_n(&out, "}", 1);
  int ok = pb_ext_write_atomic(spath, out.data, out.len);
  pb_sbuf_free(&out);
  pb_json_free(cur);
  return ok;
}

static inline int pb_ext_storage_remove_keys(const char *ext_dir,
                                             const char *area,
                                             const pb_json *keys_arr) {
  if (!ext_dir)
    return 0;
  char spath[PATH_MAX];
  snprintf(spath, sizeof(spath), "%s/storage_%s.json", ext_dir,
           (area && strcmp(area, "sync") == 0) ? "sync" : "local");
  size_t cur_len = 0;
  char *cur_txt = pb_ext_read_file_text(spath, &cur_len);
  pb_json *cur = cur_txt ? pb_json_parse(cur_txt, cur_len) : NULL;
  free(cur_txt);

  pb_sbuf out;
  pb_sbuf_init(&out, 128);
  pb_sbuf_append_n(&out, "{", 1);
  int first = 1;
  if (cur && cur->type == PB_J_OBJ) {
    for (size_t i = 0; i < cur->kv_count; ++i) {
      int drop = 0;
      if (keys_arr && keys_arr->type == PB_J_ARR) {
        for (size_t k = 0; k < keys_arr->item_count; ++k) {
          const char *ks = pb_json_str(keys_arr->items[k]);
          if (ks && strcmp(ks, cur->kvs[i].key) == 0) {
            drop = 1;
            break;
          }
        }
      }
      if (drop)
        continue;
      if (!first)
        pb_sbuf_append_n(&out, ",", 1);
      first = 0;
      pb_sbuf_append_json_str(&out, cur->kvs[i].key);
      pb_sbuf_append_n(&out, ":", 1);
      pb_sbuf_append_json_val(&out, cur->kvs[i].val);
    }
  }
  pb_sbuf_append_n(&out, "}", 1);
  int ok = pb_ext_write_atomic(spath, out.data, out.len);
  pb_sbuf_free(&out);
  pb_json_free(cur);
  return ok;
}

static inline int pb_ext_storage_clear(const char *ext_dir, const char *area) {
  if (!ext_dir)
    return 0;
  char spath[PATH_MAX];
  snprintf(spath, sizeof(spath), "%s/storage_%s.json", ext_dir,
           (area && strcmp(area, "sync") == 0) ? "sync" : "local");
  return pb_ext_write_atomic(spath, "{}", 2);
}

// ---- webRequest hook matching ----------------------------------------------

static inline int pb_ext_wr_hook_matches_ex(const pb_ext_wr_hook *h,
                                            const char *ev_name,
                                            const char *url,
                                            const char *rtype_str,
                                            int require_blocking) {
  if (!h || strcmp(h->event_name, ev_name) != 0)
    return 0;
  if (require_blocking && !h->blocking)
    return 0;
  if (h->type_count > 0 && rtype_str) {
    int type_ok = 0;
    for (int i = 0; i < h->type_count; ++i) {
      if (strcmp(h->types[i], rtype_str) == 0) {
        type_ok = 1;
        break;
      }
    }
    if (!type_ok)
      return 0;
  }
  if (h->pattern_count == 0)
    return 1;
  for (int i = 0; i < h->pattern_count; ++i) {
    if (pb_ext_match_pattern(h->patterns[i], url))
      return 1;
  }
  return 0;
}

static inline int pb_ext_wr_hook_matches(const pb_ext_wr_hook *h,
                                         const char *ev_name, const char *url,
                                         const char *rtype_str) {
  return pb_ext_wr_hook_matches_ex(h, ev_name, url, rtype_str, 1);
}

static inline int pb_ext_dyn_cs_matches_url(const pb_ext_dyn_cs *cs,
                                            const char *url) {
  if (!cs || !url)
    return 0;
  int matched = 0;
  for (int i = 0; i < cs->match_count; ++i) {
    if (pb_ext_match_pattern(cs->matches[i], url)) {
      matched = 1;
      break;
    }
  }
  if (!matched)
    return 0;
  for (int i = 0; i < cs->exclude_count; ++i) {
    if (pb_ext_match_pattern(cs->exclude_matches[i], url))
      return 0;
  }
  return 1;
}

// ---- Global Extension Registry State ---------------------------------------

typedef struct pb_ext_registry {
  pthread_mutex_t mu;
  char root_dir[PATH_MAX]; // <profile_dir>/extensions or /tmp/pb-ext-<pid>
  int ephemeral;
  pb_ext_record items[PB_EXT_MAX_LOADED];
  int count;

  // Latest tab/bookmark/history JSON pushed from C++ program.cc
  char *tabs_json;
  char *bookmarks_json;
  char *history_json;

  // Ring queue of browser UI actions requested by extensions (tabs.create, etc.)
  char *ui_actions[PB_EXT_MAX_UI_ACTIONS];
  int ui_action_head;
  int ui_action_tail;
} pb_ext_registry;

static pb_ext_registry g_ext_reg = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
};

static inline void pb_ext_reg_push_ui_action_locked(const char *json) {
  if (!json)
    return;
  int next_tail = (g_ext_reg.ui_action_tail + 1) % PB_EXT_MAX_UI_ACTIONS;
  if (next_tail == g_ext_reg.ui_action_head) {
    free(g_ext_reg.ui_actions[g_ext_reg.ui_action_head]);
    g_ext_reg.ui_actions[g_ext_reg.ui_action_head] = NULL;
    g_ext_reg.ui_action_head =
        (g_ext_reg.ui_action_head + 1) % PB_EXT_MAX_UI_ACTIONS;
  }
  size_t n = strlen(json);
  char *cp = (char *)malloc(n + 1);
  if (!cp)
    return;
  memcpy(cp, json, n + 1);
  g_ext_reg.ui_actions[g_ext_reg.ui_action_tail] = cp;
  g_ext_reg.ui_action_tail = next_tail;
}

static inline int pb_ext_reg_pop_ui_action(char *out_json, size_t cap) {
  if (!out_json || cap == 0)
    return 0;
  out_json[0] = '\0';
  pthread_mutex_lock(&g_ext_reg.mu);
  if (g_ext_reg.ui_action_head == g_ext_reg.ui_action_tail) {
    pthread_mutex_unlock(&g_ext_reg.mu);
    return 0;
  }
  char *item = g_ext_reg.ui_actions[g_ext_reg.ui_action_head];
  g_ext_reg.ui_actions[g_ext_reg.ui_action_head] = NULL;
  g_ext_reg.ui_action_head =
      (g_ext_reg.ui_action_head + 1) % PB_EXT_MAX_UI_ACTIONS;
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (!item)
    return 0;
  snprintf(out_json, cap, "%s", item);
  free(item);
  return 1;
}

static inline void pb_ext_reg_save_index_locked(void) {
  if (g_ext_reg.ephemeral || g_ext_reg.root_dir[0] == '\0')
    return;
  char idx_path[PATH_MAX + 32];
  snprintf(idx_path, sizeof(idx_path), "%s/extensions.json",
           g_ext_reg.root_dir);
  pb_sbuf sb;
  pb_sbuf_init(&sb, 512);
  pb_sbuf_append(&sb, "[\n");
  for (int i = 0; i < g_ext_reg.count; ++i) {
    const pb_ext_record *r = &g_ext_reg.items[i];
    if (i > 0)
      pb_sbuf_append(&sb, ",\n");
    pb_sbuf_append(&sb, "  {\"uuid\":");
    pb_sbuf_append_json_str(&sb, r->manifest.uuid);
    pb_sbuf_append(&sb, ",\"enabled\":");
    pb_sbuf_append(&sb, r->enabled ? "true" : "false");
    pb_sbuf_append(&sb, "}");
  }
  pb_sbuf_append(&sb, "\n]\n");
  pb_ext_write_atomic(idx_path, sb.data, sb.len);
  pb_sbuf_free(&sb);
}

static inline int pb_ext_reg_find_locked(const char *uuid) {
  if (!uuid || uuid[0] == '\0')
    return -1;
  for (int i = 0; i < g_ext_reg.count; ++i) {
    if (strcmp(g_ext_reg.items[i].manifest.uuid, uuid) == 0)
      return i;
  }
  return -1;
}

static inline void pb_ext_reg_init_root(const char *profile_dir) {
  pthread_mutex_lock(&g_ext_reg.mu);
  if (profile_dir && profile_dir[0] != '\0') {
    snprintf(g_ext_reg.root_dir, sizeof(g_ext_reg.root_dir), "%s/extensions",
             profile_dir);
    g_ext_reg.ephemeral = 0;
  } else {
    snprintf(g_ext_reg.root_dir, sizeof(g_ext_reg.root_dir),
             "/tmp/progressive-browser-ext-%ld", (long)getpid());
    g_ext_reg.ephemeral = 1;
  }
  pb_zip_mkdir_p(g_ext_reg.root_dir);

  // Restore persisted extensions from extensions.json if present.
  char idx_path[PATH_MAX + 32];
  snprintf(idx_path, sizeof(idx_path), "%s/extensions.json",
           g_ext_reg.root_dir);
  size_t ilen = 0;
  char *itxt = pb_ext_read_file_text(idx_path, &ilen);
  if (itxt) {
    pb_json *arr = pb_json_parse(itxt, ilen);
    free(itxt);
    if (arr && arr->type == PB_J_ARR) {
      for (size_t i = 0;
           i < arr->item_count && g_ext_reg.count < PB_EXT_MAX_LOADED; ++i) {
        const pb_json *it = arr->items[i];
        const char *uuid = pb_json_str(pb_json_get(it, "uuid"));
        const pb_json *en = pb_json_get(it, "enabled");
        if (!uuid || uuid[0] == '\0' || pb_ext_reg_find_locked(uuid) >= 0)
          continue;
        char edir[PATH_MAX + 80];
        snprintf(edir, sizeof(edir), "%s/%s", g_ext_reg.root_dir, uuid);
        pb_ext_record *rec = &g_ext_reg.items[g_ext_reg.count];
        memset(rec, 0, sizeof(*rec));
        char err[128] = "";
        if (pb_ext_parse_manifest_dir(edir, &rec->manifest, err, sizeof(err))) {
          pb_ext_gen_token(rec->cs_token);
          rec->enabled = (en && en->type == PB_J_BOOL) ? en->bval : 1;
          snprintf(rec->badge_color, sizeof(rec->badge_color), "#4A6CF7");
          pb_ext_record_load_icon_locked(rec, NULL);
          g_ext_reg.count++;
        }
      }
    }
    pb_json_free(arr);
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
}

static inline int pb_ext_reg_install_from_path(const char *source_path,
                                               char *out_uuid, size_t uuid_cap,
                                               char *out_err, size_t err_cap) {
  if (out_uuid && uuid_cap > 0)
    out_uuid[0] = '\0';
  if (out_err && err_cap > 0)
    out_err[0] = '\0';
  if (!source_path || source_path[0] == '\0') {
    if (out_err && err_cap > 0)
      snprintf(out_err, err_cap, "Provide a path to a Firefox .xpi file or unpacked folder");
    return 0;
  }

  // Expand leading "~/" using HOME.
  char resolved[PATH_MAX];
  if (source_path[0] == '~' && source_path[1] == '/') {
    const char *home = getenv("HOME");
    snprintf(resolved, sizeof(resolved), "%s%s", home ? home : "",
             source_path + 1);
  } else {
    snprintf(resolved, sizeof(resolved), "%s", source_path);
  }

  struct stat st;
  if (stat(resolved, &st) != 0) {
    if (out_err && err_cap > 0)
      snprintf(out_err, err_cap, "File or folder not found: %s", resolved);
    return 0;
  }

  pthread_mutex_lock(&g_ext_reg.mu);
  if (g_ext_reg.root_dir[0] == '\0') {
    snprintf(g_ext_reg.root_dir, sizeof(g_ext_reg.root_dir),
             "/tmp/progressive-browser-ext-%ld", (long)getpid());
    g_ext_reg.ephemeral = 1;
    pb_zip_mkdir_p(g_ext_reg.root_dir);
  }
  char root_copy[PATH_MAX];
  snprintf(root_copy, sizeof(root_copy), "%s", g_ext_reg.root_dir);
  pthread_mutex_unlock(&g_ext_reg.mu);

  // Extract or copy into staging dir first, validate manifest.json, then move
  // atomically into <root>/<uuid>.
  char stage_dir[PATH_MAX + 64];
  snprintf(stage_dir, sizeof(stage_dir), "%s/.stage-%ld-%u", root_copy,
           (long)getpid(), (unsigned)time(NULL));
  pb_zip_remove_dir_recursive(stage_dir, 0);

  int extracted = 0;
  if (S_ISDIR(st.st_mode)) {
    extracted = pb_zip_copy_dir_recursive(resolved, stage_dir, 0);
    if (!extracted && out_err && err_cap > 0)
      snprintf(out_err, err_cap, "Failed to copy unpacked extension folder");
  } else {
    extracted = pb_zip_extract_to_dir(resolved, stage_dir, out_err, err_cap);
  }
  if (!extracted) {
    pb_zip_remove_dir_recursive(stage_dir, 0);
    return 0;
  }

  pb_ext_manifest *parsed =
      (pb_ext_manifest *)calloc(1, sizeof(pb_ext_manifest));
  if (!parsed) {
    pb_zip_remove_dir_recursive(stage_dir, 0);
    if (out_err && err_cap > 0)
      snprintf(out_err, err_cap, "Out of memory parsing extension manifest");
    return 0;
  }
  if (!pb_ext_parse_manifest_dir(stage_dir, parsed, out_err, err_cap)) {
    free(parsed);
    pb_zip_remove_dir_recursive(stage_dir, 0);
    return 0;
  }

  char final_dir[PATH_MAX + 80];
  snprintf(final_dir, sizeof(final_dir), "%s/%s", root_copy, parsed->uuid);
  pb_zip_remove_dir_recursive(final_dir, 0);
  if (rename(stage_dir, final_dir) != 0) {
    free(parsed);
    pb_zip_remove_dir_recursive(stage_dir, 0);
    if (out_err && err_cap > 0)
      snprintf(out_err, err_cap, "Failed to finalize extension install directory");
    return 0;
  }
  // Re-parse pointing at final_dir so manifest.dir is canonical.
  pb_ext_parse_manifest_dir(final_dir, parsed, out_err, err_cap);

  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(parsed->uuid);
  if (idx < 0) {
    if (g_ext_reg.count >= PB_EXT_MAX_LOADED) {
      pthread_mutex_unlock(&g_ext_reg.mu);
      free(parsed);
      if (out_err && err_cap > 0)
        snprintf(out_err, err_cap, "Maximum extension limit (%d) reached",
                 PB_EXT_MAX_LOADED);
      return 0;
    }
    idx = g_ext_reg.count++;
    memset(&g_ext_reg.items[idx], 0, sizeof(g_ext_reg.items[idx]));
  }
  pb_ext_record *rec = &g_ext_reg.items[idx];
  void *old_bg = rec->bg_host;
  pb_ext_record_free_dyn_locked(rec);
  free(rec->icon_rgba);
  rec->icon_rgba = NULL;
  rec->icon_w = 0;
  rec->icon_h = 0;
  rec->manifest = *parsed;
  rec->bg_host = old_bg;
  if (rec->cs_token[0] == '\0')
    pb_ext_gen_token(rec->cs_token);
  rec->enabled = 1;
  rec->wr_hook_count = 0;
  rec->menu_count = 0;
  rec->action_icon_override[0] = '\0';
  if (rec->badge_color[0] == '\0')
    snprintf(rec->badge_color, sizeof(rec->badge_color), "#4A6CF7");
  pb_ext_record_load_icon_locked(rec, NULL);
  pb_ext_reg_save_index_locked();
  pthread_mutex_unlock(&g_ext_reg.mu);

  if (out_uuid && uuid_cap > 0)
    snprintf(out_uuid, uuid_cap, "%s", parsed->uuid);
  free(parsed);
  return 1;
}

static inline int pb_ext_reg_list(pb_engine_ext_info *out_items,
                                  int max_count) {
  if (!out_items || max_count <= 0)
    return 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int n = g_ext_reg.count < max_count ? g_ext_reg.count : max_count;
  for (int i = 0; i < n; ++i) {
    const pb_ext_record *r = &g_ext_reg.items[i];
    pb_engine_ext_info *o = &out_items[i];
    memset(o, 0, sizeof(*o));
    snprintf(o->uuid, sizeof(o->uuid), "%s", r->manifest.uuid);
    snprintf(o->gecko_id, sizeof(o->gecko_id), "%s", r->manifest.gecko_id);
    snprintf(o->name, sizeof(o->name), "%s", r->manifest.name);
    snprintf(o->version, sizeof(o->version), "%s", r->manifest.version);
    snprintf(o->description, sizeof(o->description), "%s",
             r->manifest.description);
    snprintf(o->action_title, sizeof(o->action_title), "%s",
             r->action_title_override[0] ? r->action_title_override
                                         : r->manifest.action_title);
    const char *pop = r->action_popup_override[0] ? r->action_popup_override
                                                  : r->manifest.action_popup;
    if (pop && pop[0] != '\0') {
      snprintf(o->popup_url, sizeof(o->popup_url), "moz-extension://%s/%s",
               r->manifest.uuid, pop[0] == '/' ? (pop + 1) : pop);
    }
    if (r->manifest.options_page[0] != '\0') {
      snprintf(o->options_url, sizeof(o->options_url), "moz-extension://%s/%s",
               r->manifest.uuid,
               r->manifest.options_page[0] == '/'
                   ? (r->manifest.options_page + 1)
                   : r->manifest.options_page);
    }
    snprintf(o->badge_text, sizeof(o->badge_text), "%s", r->badge_text);
    snprintf(o->badge_color, sizeof(o->badge_color), "%s", r->badge_color);
    o->manifest_version = r->manifest.manifest_version;
    o->enabled = r->enabled;
    o->bg_running = r->bg_running;
    o->content_script_count = r->manifest.content_script_count;
    o->webrequest_hook_count = r->wr_hook_count;
    o->dnr_rule_count = r->manifest.dnr_rule_count;
    o->blocked_count = r->blocked_count;
    o->menu_count = r->menu_count;
    o->dynamic_cs_count = r->dyn_cs_count;
    o->filter_count = r->filter_count;
    o->icon_w = r->icon_w;
    o->icon_h = r->icon_h;
    o->icon_rev = r->icon_rev;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  return n;
}

static inline int pb_ext_reg_copy_icon_rgba(const char *uuid, uint8_t *dst_rgba,
                                            size_t dst_bytes, int *out_w,
                                            int *out_h, uint64_t *out_rev) {
  if (!uuid || !dst_rgba || !out_w || !out_h || !out_rev)
    return 0;
  int ok = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0) {
    const pb_ext_record *r = &g_ext_reg.items[idx];
    size_t need = (r->icon_w > 0 && r->icon_h > 0)
                      ? (size_t)r->icon_w * (size_t)r->icon_h * 4u
                      : 0u;
    if (r->icon_rgba && need > 0u && dst_bytes >= need) {
      memcpy(dst_rgba, r->icon_rgba, need);
      *out_w = r->icon_w;
      *out_h = r->icon_h;
      *out_rev = r->icon_rev;
      ok = 1;
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  return ok;
}

static inline int pb_ext_reg_list_menus(pb_engine_ext_menu_item *out_items,
                                        int max_count) {
  if (!out_items || max_count <= 0)
    return 0;
  int n = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count && n < max_count; ++i) {
    const pb_ext_record *r = &g_ext_reg.items[i];
    if (!r->enabled)
      continue;
    for (int m = 0; m < r->menu_count && n < max_count; ++m) {
      const pb_ext_menu_record *mr = &r->menus[m];
      if (!mr->visible || !mr->enabled || mr->title[0] == '\0')
        continue;
      pb_engine_ext_menu_item *o = &out_items[n++];
      memset(o, 0, sizeof(*o));
      snprintf(o->ext_uuid, sizeof(o->ext_uuid), "%s", r->manifest.uuid);
      snprintf(o->ext_name, sizeof(o->ext_name), "%s", r->manifest.name);
      snprintf(o->menu_id, sizeof(o->menu_id), "%s", mr->id);
      snprintf(o->title, sizeof(o->title), "%s", mr->title);
      snprintf(o->contexts, sizeof(o->contexts), "%s",
               mr->contexts[0] ? mr->contexts : "page");
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  return n;
}

#endif // PB_EXT_STORE_H
