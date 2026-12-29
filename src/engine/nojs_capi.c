// SPDX-License-Identifier: AGPL-3.0-only
// nojs_capi.c: Progressive Browser's Zero-JS pure-C11 web engine backend
// implementing pb_engine_capi.h with ZERO JavaScript engine (no V8, no
// Chromium). Runs identically on Desktop Linux and Android (arm64-v8a /
// armeabi-v7a) with live HTTP/HTTPS (OpenSSL), HTML5 + <noscript>, PNG
// rendering, clickable links, touch/wheel scrolling, container cookies, and
// shared pb_image_filter.h enforcement.
#define _POSIX_C_SOURCE 200809L

#include "pb_engine_capi.h"
#include "pb_features.h"
#include "pb_nojs_font.h"
#include "pb_nojs_html.h"
#include "pb_nojs_net.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define PB_NOJS_MAX_HIST 32
#define PB_NOJS_MAX_HITLINKS 512
#define PB_NOJS_MAX_DL 32

static pthread_mutex_t g_nojs_dl_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_engine_download_info g_nojs_downloads[PB_NOJS_MAX_DL];
static int g_nojs_dl_count = 0;
static uint32_t g_nojs_dl_next_id = 1;

static void nojs_record_download(const char *url, const char *filename,
                                 const char *full_path, int64_t total_bytes) {
  pthread_mutex_lock(&g_nojs_dl_mu);
  if (g_nojs_dl_count >= PB_NOJS_MAX_DL) {
    memmove(&g_nojs_downloads[0], &g_nojs_downloads[1],
            sizeof(g_nojs_downloads[0]) * (PB_NOJS_MAX_DL - 1));
    g_nojs_dl_count = PB_NOJS_MAX_DL - 1;
  }
  pb_engine_download_info *d = &g_nojs_downloads[g_nojs_dl_count++];
  memset(d, 0, sizeof(*d));
  d->id = g_nojs_dl_next_id++;
  d->percent = 100;
  d->in_progress = 0;
  d->complete = 1;
  d->canceled = 0;
  d->received_bytes = total_bytes;
  d->total_bytes = total_bytes;
  snprintf(d->filename, sizeof(d->filename), "%s", filename ? filename : "download.bin");
  snprintf(d->full_path, sizeof(d->full_path), "%s", full_path ? full_path : "");
  snprintf(d->url, sizeof(d->url), "%s", url ? url : "");
  pthread_mutex_unlock(&g_nojs_dl_mu);
}

typedef struct pb_nojs_hitlink {
  int x0, y0, x1, y1; // document-space coordinates (before scroll_y)
  char href[1024];
} pb_nojs_hitlink;

#define PB_NOJS_MAX_HITFORMS 16
typedef struct pb_nojs_hitform {
  int x0, y0, x1, y1;
  char action[1024];
  char hidden_query[256];
  char name[128];
  char placeholder[128];
} pb_nojs_hitform;

struct pb_engine_tab {
  pthread_mutex_t mu;
  atomic_int ref_count;
  atomic_int alive;
  uint64_t app_tab_id;
  char container_key[32];

  pb_engine_tab_state state;
  pb_nojs_doc doc;
  int has_doc;
  char error_msg[384];
  int http_status;

  // Navigation history stack
  char history[PB_NOJS_MAX_HIST][2048];
  int hist_count;
  int hist_pos;
  uint64_t nav_gen;

  // Viewport & interaction state
  int width;
  int height;
  int zoom_percent;
  int scroll_y;
  int content_h;
  int drag_active;
  int drag_start_y;
  int drag_last_y;
  int drag_moved;
  char find_query[128];
  int find_match_case;
  int find_target_idx;
  int find_match_y[64];
  int find_match_y_count;

  // Clickable link & interactive GET form hit-boxes rebuilt during layout/render
  pb_nojs_hitlink links[PB_NOJS_MAX_HITLINKS];
  int link_count;
  pb_nojs_hitform forms[PB_NOJS_MAX_HITFORMS];
  int form_count;
  int focused_form; // -1 if none
  char form_text[256];

  // Software RGBA8888 pixel surface
  uint8_t *rgba;
  size_t rgba_cap;
};

static pthread_mutex_t g_nojs_pol_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_engine_policy g_nojs_policy = {
    .tracking_protection = 1,
    .block_tracking_content = 1,
    .https_only = 0,
    .send_dnt = 1,
    .send_gpc = 1,
    .trim_referer = 1,
    .block_third_party_cookies = 1,
    .block_hyperlink_auditing = 1,
    .javascript_enabled = 0,
    .webrtc_disable_non_proxied_udp = 1,
    .block_popups = 1,
    .accept_languages = "en-US,en",
    .image_filter_strip_accept = 1,
    .block_local_network_access = 1,
    .block_speculation_prefetch = 1,
    .harden_tls_hsts_altsvc = 1,
    .proxy_fail_closed = 1,
    .strip_tracking_params = 1,
    .block_bounce_tracking = 1,
    .ephemeral_engine_cache = 0,
    .sqlite_secure_delete = 1,
    .block_service_workers = 1,
    .jit_default_disabled = 0,
    .webgl_default_disabled = 0,
    .matrix_firewall_enabled = 0,
    .matrix_block_mask = PB_MATRIX_DEFAULT_MASK,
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
};

static int g_nojs_init = 0;

static pb_engine_policy nojs_snapshot_policy(void) {
  pb_engine_policy cp;
  pthread_mutex_lock(&g_nojs_pol_mu);
  cp = g_nojs_policy;
  pthread_mutex_unlock(&g_nojs_pol_mu);
  cp.javascript_enabled = 0; // Zero-JS build invariant
  return cp;
}

static void nojs_tab_add_ref(pb_engine_tab *t) {
  atomic_fetch_add(&t->ref_count, 1);
}

static void nojs_tab_release(pb_engine_tab *t) {
  if (atomic_fetch_sub(&t->ref_count, 1) == 1) {
    pb_nojs_doc_free(&t->doc);
    free(t->rgba);
    pthread_mutex_destroy(&t->mu);
    free(t);
  }
}

// ---- Software RGBA8888 Primitives ------------------------------------------

static inline void px_fill_rect(uint8_t *buf, int w, int h, int x0, int y0,
                                int rw, int rh, uint32_t rgba_hex) {
  if (!buf || rw <= 0 || rh <= 0)
    return;
  int x1 = x0 + rw, y1 = y0 + rh;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > w) x1 = w;
  if (y1 > h) y1 = h;
  uint8_t r = (uint8_t)((rgba_hex >> 24) & 0xFFu);
  uint8_t g = (uint8_t)((rgba_hex >> 16) & 0xFFu);
  uint8_t b = (uint8_t)((rgba_hex >> 8) & 0xFFu);
  uint8_t a = (uint8_t)(rgba_hex & 0xFFu);
  for (int y = y0; y < y1; ++y) {
    uint8_t *row = buf + ((size_t)y * (size_t)w + (size_t)x0) * 4u;
    for (int x = x0; x < x1; ++x) {
      row[0] = r; row[1] = g; row[2] = b; row[3] = a;
      row += 4;
    }
  }
}

static inline void px_draw_glyph(uint8_t *buf, int w, int h, int gx, int gy,
                                 uint32_t cp, int sx, int sy, int bold,
                                 uint32_t rgba_hex) {
  if (!buf || gy + 8 * sy <= 0 || gy >= h || gx + 8 * sx <= 0 || gx >= w)
    return;
  const uint8_t *rows = pb_nojs_glyph(cp);
  uint8_t r = (uint8_t)((rgba_hex >> 24) & 0xFFu);
  uint8_t g = (uint8_t)((rgba_hex >> 16) & 0xFFu);
  uint8_t b = (uint8_t)((rgba_hex >> 8) & 0xFFu);
  uint8_t a = (uint8_t)(rgba_hex & 0xFFu);
  for (int ry = 0; ry < 8; ++ry) {
    uint8_t bits = rows[ry];
    if (bold) bits |= (uint8_t)(bits >> 1);
    if (!bits) continue;
    for (int rx = 0; rx < 8; ++rx) {
      if (!(bits & (uint8_t)(0x80u >> rx)))
        continue;
      int py0 = gy + ry * sy;
      int px0 = gx + rx * sx;
      for (int dy = 0; dy < sy; ++dy) {
        int py = py0 + dy;
        if (py < 0 || py >= h) continue;
        for (int dx = 0; dx < sx; ++dx) {
          int px = px0 + dx;
          if (px < 0 || px >= w) continue;
          uint8_t *p = buf + ((size_t)py * (size_t)w + (size_t)px) * 4u;
          p[0] = r; p[1] = g; p[2] = b; p[3] = a;
        }
      }
    }
  }
}

static void px_draw_text_line(uint8_t *buf, int w, int h, int x, int y,
                              const char *text, int sx, int sy, int bold,
                              uint32_t col, int max_x) {
  size_t len = text ? strlen(text) : 0u;
  size_t pos = 0;
  int cx = x;
  int adv = 8 * sx;
  while (pos < len && cx + adv <= max_x) {
    uint32_t cp = pb_utf8_next(text, len, &pos);
    if (cp == '\n' || cp == '\r') break;
    px_draw_glyph(buf, w, h, cx, y, cp, sx, sy, bold, col);
    cx += adv;
  }
}

static void px_blit_rgba(uint8_t *dst, int dw, int dh, int dx, int dy,
                         const uint8_t *src, int sw, int sh, int max_w) {
  if (!dst || !src || sw <= 0 || sh <= 0)
    return;
  int tw = sw > max_w ? max_w : sw;
  int th = (tw == sw) ? sh : (int)((int64_t)sh * tw / sw);
  if (th <= 0) th = 1;
  for (int y = 0; y < th; ++y) {
    int py = dy + y;
    if (py < 0 || py >= dh) continue;
    int sy = (int)((int64_t)y * sh / th);
    for (int x = 0; x < tw; ++x) {
      int px = dx + x;
      if (px < 0 || px >= dw) continue;
      int sx = (int)((int64_t)x * sw / tw);
      const uint8_t *sp = src + ((size_t)sy * (size_t)sw + (size_t)sx) * 4u;
      uint8_t *dp = dst + ((size_t)py * (size_t)dw + (size_t)px) * 4u;
      uint32_t alpha = sp[3];
      if (alpha == 255u) {
        dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255u;
      } else if (alpha > 0u) {
        uint32_t inv = 255u - alpha;
        dp[0] = (uint8_t)((sp[0] * alpha + dp[0] * inv) / 255u);
        dp[1] = (uint8_t)((sp[1] * alpha + dp[1] * inv) / 255u);
        dp[2] = (uint8_t)((sp[2] * alpha + dp[2] * inv) / 255u);
        dp[3] = 255u;
      }
    }
  }
}

// ---- Document Layout & Rendering (called under tab->mu) --------------------

static void nojs_render_locked(pb_engine_tab *t) {
  int w = t->width > 64 ? t->width : 640;
  int h = t->height > 64 ? t->height : 480;
  size_t need = (size_t)w * (size_t)h * 4u;
  if (need > t->rgba_cap) {
    uint8_t *nb = (uint8_t *)realloc(t->rgba, need);
    if (!nb)
      return;
    t->rgba = nb;
    t->rgba_cap = need;
  }

  // Firefox-harmonized dark slate reader surface for crisp contrast.
  const uint32_t kBg       = 0x1C1B22FFu;
  const uint32_t kRibbonBg = 0x252430FFu;
  const uint32_t kRibbonBd = 0x3A3948FFu;
  const uint32_t kText     = 0xEAEAEFFFu;
  const uint32_t kMuted    = 0xA8A6B8FFu;
  const uint32_t kHeading  = 0xFFFFFFFFu;
  const uint32_t kLink     = 0x66B2FFFFu;
  const uint32_t kCodeBg   = 0x141319FFu;
  const uint32_t kQuoteBar = 0x66B2FFFFu;
  const uint32_t kAccent   = 0x5CE6A0FFu;
  const uint32_t kWarn     = 0xFF8A80FFu;
  const uint32_t kFindBg   = 0x8F7200FFu;

  pb_engine_policy pol = nojs_snapshot_policy();
  int reader_mode = pol.reader_mode ? 1 : 0;
  int zoom_text_only = pol.zoom_text_only ? 1 : 0;
  const uint32_t kBgEff = reader_mode ? 0x16151BFFu : kBg;
  px_fill_rect(t->rgba, w, h, 0, 0, w, h, kBgEff);

  int scale = (t->zoom_percent >= 145) ? 2 : 1;
  int base_sx = scale;
  int base_sy = scale * 2; // 8x16 at 100%, 16x32 at >=145%
  int pad_x = reader_mode ? (w > 780 ? (w - 680) / 2 : 20)
                          : ((w < 540) ? 14 : (w > 960 ? (w - 860) / 2 : 32));
  int max_x = w - pad_x;
  int ribbon_h = 30;

  t->link_count = 0;
  t->form_count = 0;
  t->state.find_count = 0;
  t->find_match_y_count = 0;

  // Layout & draw content below sticky Zero-JS ribbon.
  int doc_y = ribbon_h + 18;
  int scroll = t->scroll_y;

  if (t->state.loading && !t->has_doc) {
    char msg[512];
    snprintf(msg, sizeof(msg), "Loading %.450s (Zero-JS engine)...", t->state.url);
    px_draw_text_line(t->rgba, w, h, pad_x, doc_y - scroll, msg, base_sx,
                      base_sy, 0, kMuted, max_x);
    doc_y += 32;
  } else if (t->error_msg[0] != '\0') {
    px_draw_text_line(t->rgba, w, h, pad_x, doc_y - scroll,
                      "Unable to load page", base_sx * 2, base_sy * 2, 1, kWarn,
                      max_x);
    doc_y += 42;
    px_draw_text_line(t->rgba, w, h, pad_x, doc_y - scroll, t->error_msg,
                      base_sx, base_sy, 0, kText, max_x);
    doc_y += 28;
    px_draw_text_line(t->rgba, w, h, pad_x, doc_y - scroll, t->state.url,
                      base_sx, base_sy, 0, kMuted, max_x);
    doc_y += 32;
  } else if (t->has_doc) {
    int find_len = (int)strlen(t->find_query);
    for (int bi = 0; bi < t->doc.block_count; ++bi) {
      const pb_nojs_block *blk = &t->doc.blocks[bi];
      if (blk->kind == PB_BLK_HR) {
        px_fill_rect(t->rgba, w, h, pad_x, doc_y + 8 - scroll, max_x - pad_x, 1,
                     kRibbonBd);
        doc_y += 18;
        continue;
      }
      if (blk->kind == PB_BLK_FORM_INPUT) {
        int fw = max_x - pad_x;
        if (fw > 460) fw = 460;
        if (fw < 140) fw = 140;
        int fh = 8 * base_sy + 14;
        int fi = t->form_count;
        if (fi < PB_NOJS_MAX_HITFORMS) {
          pb_nojs_hitform *hf = &t->forms[t->form_count++];
          hf->x0 = pad_x;
          hf->y0 = doc_y;
          hf->x1 = pad_x + fw;
          hf->y1 = doc_y + fh;
          snprintf(hf->action, sizeof(hf->action), "%s", blk->form_action);
          snprintf(hf->hidden_query, sizeof(hf->hidden_query), "%s",
                   blk->form_hidden_query);
          snprintf(hf->name, sizeof(hf->name), "%s", blk->input_name);
          snprintf(hf->placeholder, sizeof(hf->placeholder), "%s",
                   blk->input_placeholder);
        }
        int is_foc = (t->focused_form == fi);
        px_fill_rect(t->rgba, w, h, pad_x, doc_y - scroll, fw, fh, kCodeBg);
        px_fill_rect(t->rgba, w, h, pad_x, doc_y - scroll, fw, is_foc ? 2 : 1,
                     is_foc ? kLink : kRibbonBd);
        px_fill_rect(t->rgba, w, h, pad_x, doc_y + fh - (is_foc ? 2 : 1) - scroll,
                     fw, is_foc ? 2 : 1, is_foc ? kLink : kRibbonBd);
        char display[320];
        if (is_foc) {
          snprintf(display, sizeof(display), "%s_", t->form_text);
        } else if (blk->input_value[0] != '\0') {
          snprintf(display, sizeof(display), "%s", blk->input_value);
        } else {
          snprintf(display, sizeof(display), "[Search: %s — click & press Enter]",
                   blk->input_placeholder);
        }
        px_draw_text_line(t->rgba, w, h, pad_x + 8, doc_y + 7 - scroll, display,
                          base_sx, base_sy, 0, is_foc ? kHeading : kMuted,
                          pad_x + fw - 8);
        doc_y += fh + 10;
        continue;
      }
      if (blk->kind == PB_BLK_IMG) {
        if (blk->img_rgba && blk->img_w > 0 && blk->img_h > 0) {
          int avail = max_x - pad_x;
          int target_w = (!zoom_text_only && t->zoom_percent != 100)
                             ? (blk->img_w * t->zoom_percent / 100)
                             : blk->img_w;
          if (target_w < 16) target_w = 16;
          int draw_w = target_w > avail ? avail : target_w;
          int draw_h = (draw_w == blk->img_w)
                           ? blk->img_h
                           : (int)((int64_t)blk->img_h * draw_w / blk->img_w);
          px_blit_rgba(t->rgba, w, h, pad_x, doc_y - scroll, blk->img_rgba,
                       blk->img_w, blk->img_h, draw_w);
          doc_y += draw_h + 12;
        } else {
          char chip[320];
          snprintf(chip, sizeof(chip),
                   blk->img_blocked ? "[Image blocked by policy: %s]" : "[IMG: %s]",
                   blk->img_alt);
          px_fill_rect(t->rgba, w, h, pad_x, doc_y - scroll,
                       max_x - pad_x > 360 ? 360 : (max_x - pad_x),
                       8 * base_sy + 8, kCodeBg);
          px_draw_text_line(t->rgba, w, h, pad_x + 8, doc_y + 4 - scroll, chip,
                            base_sx, base_sy, 0,
                            blk->img_blocked ? kWarn : kMuted, max_x - 8);
          doc_y += 8 * base_sy + 16;
        }
        continue;
      }

      int sx = base_sx, sy = base_sy, bold = 0;
      int bx = pad_x;
      uint32_t col = kText;
      int extra_gap = 10;
      if (blk->kind == PB_BLK_H1) {
        sx = base_sx * 2; sy = base_sy * 2; bold = 1; col = kHeading; extra_gap = 14;
      } else if (blk->kind == PB_BLK_H2) {
        sx = base_sx + 1; sy = base_sy + 1; bold = 1; col = kHeading; extra_gap = 12;
      } else if (blk->kind == PB_BLK_H3) {
        bold = 1; col = kHeading; extra_gap = 10;
      } else if (blk->kind == PB_BLK_LI) {
        bx = pad_x + 18;
        px_draw_glyph(t->rgba, w, h, pad_x + 4, doc_y - scroll, 0x2022u, sx, sy,
                      0, kAccent);
        extra_gap = 6;
      } else if (blk->kind == PB_BLK_QUOTE) {
        bx = pad_x + 16;
        col = kMuted;
      } else if (blk->kind == PB_BLK_PRE) {
        bx = pad_x + 10;
      }

      int line_h = 8 * sy + 6;
      int adv = 8 * sx;
      int cx = bx;
      int block_start_y = doc_y;

      for (int si = 0; si < blk->span_count; ++si) {
        const pb_nojs_span *sp = &blk->spans[si];
        if (!sp->text) continue;
        size_t slen = strlen(sp->text);
        int is_link = (sp->href && sp->href[0] != '\0');
        uint32_t scol = is_link ? kLink : (sp->code ? kAccent : col);
        int sbold = bold || sp->bold;

        int seg_x0 = cx;
        int seg_y0 = doc_y;
        size_t pos = 0;
        while (pos < slen) {
          // Optional Find-in-Page highlight check at current byte offset.
          int in_find = 0;
          if (find_len > 0 && pos + (size_t)find_len <= slen &&
              (t->find_match_case
                   ? (strncmp(sp->text + pos, t->find_query, (size_t)find_len) == 0)
                   : (strncasecmp(sp->text + pos, t->find_query, (size_t)find_len) == 0))) {
            if (t->find_match_y_count < 64)
              t->find_match_y[t->find_match_y_count++] = doc_y;
            t->state.find_count++;
            in_find = find_len;
          }

          uint32_t cp = pb_utf8_next(sp->text, slen, &pos);
          if (cp == '\n') {
            if (is_link && cx > seg_x0 && t->link_count < PB_NOJS_MAX_HITLINKS) {
              pb_nojs_hitlink *hl = &t->links[t->link_count++];
              hl->x0 = seg_x0; hl->y0 = seg_y0; hl->x1 = cx; hl->y1 = seg_y0 + line_h;
              snprintf(hl->href, sizeof(hl->href), "%s", sp->href);
            }
            cx = bx;
            doc_y += line_h;
            seg_x0 = cx;
            seg_y0 = doc_y;
            continue;
          }
          if (cx + adv > max_x) {
            if (is_link && cx > seg_x0 && t->link_count < PB_NOJS_MAX_HITLINKS) {
              pb_nojs_hitlink *hl = &t->links[t->link_count++];
              hl->x0 = seg_x0; hl->y0 = seg_y0; hl->x1 = cx; hl->y1 = seg_y0 + line_h;
              snprintf(hl->href, sizeof(hl->href), "%s", sp->href);
            }
            cx = bx;
            doc_y += line_h;
            seg_x0 = cx;
            seg_y0 = doc_y;
            if (cp == ' ' && blk->kind != PB_BLK_PRE)
              continue;
          }
          if (in_find > 0) {
            px_fill_rect(t->rgba, w, h, cx, doc_y - scroll,
                         adv * in_find, 8 * sy + 2, kFindBg);
          }
          px_draw_glyph(t->rgba, w, h, cx, doc_y - scroll, cp, sx, sy, sbold,
                        scol);
          if (is_link) {
            px_fill_rect(t->rgba, w, h, cx, doc_y + 8 * sy - scroll, adv, 1,
                         kLink);
          }
          cx += adv;
        }
        if (is_link && cx > seg_x0 && t->link_count < PB_NOJS_MAX_HITLINKS) {
          pb_nojs_hitlink *hl = &t->links[t->link_count++];
          hl->x0 = seg_x0; hl->y0 = seg_y0; hl->x1 = cx; hl->y1 = seg_y0 + line_h;
          snprintf(hl->href, sizeof(hl->href), "%s", sp->href);
        }
      }
      if (cx > bx)
        doc_y += line_h;
      if (blk->kind == PB_BLK_QUOTE && doc_y > block_start_y) {
        px_fill_rect(t->rgba, w, h, pad_x + 4, block_start_y - scroll, 3,
                     doc_y - block_start_y - 4, kQuoteBar);
      }
      doc_y += extra_gap;
    }
  }

  t->content_h = doc_y + 40;
  int max_scroll = t->content_h > h ? (t->content_h - h) : 0;
  if (t->scroll_y > max_scroll)
    t->scroll_y = max_scroll;
  if (t->scroll_y < 0)
    t->scroll_y = 0;

  // Draw sticky Zero-JS security banner at top of viewport.
  px_fill_rect(t->rgba, w, h, 0, 0, w, ribbon_h, kRibbonBg);
  px_fill_rect(t->rgba, w, h, 0, ribbon_h - 1, w, 1, kRibbonBd);
  char ribbon[256];
  snprintf(ribbon, sizeof(ribbon),
           "PB-NoJS%s | %s | Scripts: %d | Imgs blocked: %d | Trackers: %d",
           reader_mode ? " [Reader]" : "",
           t->state.tls_version[0] ? t->state.tls_version : "Plain",
           t->has_doc ? t->doc.scripts_stripped : 0,
           t->state.blocked_images, t->state.blocked_trackers);
  px_draw_text_line(t->rgba, w, h, 12, 7, ribbon, 1, 2, 0, kAccent, w - 12);

  // Subtle scrollbar thumb when content exceeds viewport height.
  if (max_scroll > 0 && h > ribbon_h + 24) {
    int track_h = h - ribbon_h - 8;
    int thumb_h = (int)((int64_t)track_h * h / t->content_h);
    if (thumb_h < 28) thumb_h = 28;
    int thumb_y = ribbon_h + 4 +
                  (int)((int64_t)(track_h - thumb_h) * t->scroll_y / max_scroll);
    px_fill_rect(t->rgba, w, h, w - 8, thumb_y, 5, thumb_h, 0x6E6C80FFu);
  }

  t->state.width = w;
  t->state.height = h;
  t->state.frame_rev++;
}

// ---- Background Page Loader Thread -----------------------------------------

typedef struct pb_nojs_load_job {
  pb_engine_tab *tab;
  char url[2048];
  char referer[2048];
  uint64_t gen;
} pb_nojs_load_job;

static void *nojs_loader_thread(void *arg) {
  pb_nojs_load_job *job = (pb_nojs_load_job *)arg;
  pb_engine_tab *t = job->tab;
  pb_engine_policy pol = nojs_snapshot_policy();

  char ckey[32] = "";
  pthread_mutex_lock(&t->mu);
  snprintf(ckey, sizeof(ckey), "%s", t->container_key);
  pthread_mutex_unlock(&t->mu);

  int view_source = 0;
  const char *fetch_url = job->url;
  if (strncasecmp(fetch_url, "view-source:", 12) == 0) {
    view_source = 1;
    fetch_url += 12;
  }

  pb_nojs_response resp;
  int ok = pb_nojs_fetch(fetch_url, job->referer, 0, ckey, &pol, &resp);

  if (!atomic_load(&t->alive)) {
    free(resp.body);
    nojs_tab_release(t);
    free(job);
    return NULL;
  }

  pb_nojs_doc doc;
  memset(&doc, 0, sizeof(doc));
  int blocked_imgs = 0;
  int blocked_trk = resp.blocked_tracker ? 1 : 0;
  int blocked_loc = resp.blocked_local ? 1 : 0;
  int stripped_q = resp.stripped_params;

  if (ok && resp.body) {
    int is_html = (strncasecmp(resp.content_type, "text/html", 9) == 0 ||
                   strncasecmp(resp.content_type, "application/xhtml", 17) == 0 ||
                   resp.content_type[0] == '\0');
    int is_text = (strncasecmp(resp.content_type, "text/", 5) == 0 ||
                   strncasecmp(resp.content_type, "application/json", 16) == 0 ||
                   strncasecmp(resp.content_type, "application/xml", 15) == 0 ||
                   strncasecmp(resp.content_type, "application/rss", 15) == 0 ||
                   strncasecmp(resp.content_type, "application/atom", 16) == 0);
    if (view_source) {
      pb_nojs_parse_plain((const char *)resp.body, resp.body_len,
                          resp.final_url, &doc);
      snprintf(doc.title, sizeof(doc.title), "Source: %.240s", resp.final_url);
    } else if (is_html) {
      pb_nojs_parse_html((const char *)resp.body, resp.body_len, resp.final_url,
                         &doc);
      // Fetch up to 8 allowed PNG images synchronously on this loader thread.
      int fetched_imgs = 0;
      for (int i = 0; i < doc.block_count && fetched_imgs < 8; ++i) {
        if (doc.blocks[i].kind != PB_BLK_IMG || doc.blocks[i].img_url[0] == '\0')
          continue;
        pb_nojs_response ir;
        if (pb_nojs_fetch(doc.blocks[i].img_url, resp.final_url, 1, ckey, &pol,
                          &ir)) {
          if (ir.body && ir.body_len > 32) {
            pb_png_decode_rgba(ir.body, ir.body_len, &doc.blocks[i].img_rgba,
                               &doc.blocks[i].img_w, &doc.blocks[i].img_h);
          }
          free(ir.body);
          fetched_imgs++;
        } else {
          if (ir.blocked_image) {
            doc.blocks[i].img_blocked = 1;
            blocked_imgs++;
          }
          if (ir.blocked_tracker)
            blocked_trk++;
          if (ir.blocked_local)
            blocked_loc++;
          free(ir.body);
        }
      }
    } else if (!is_text && pol.downloads_dir[0] != '\0') {
      mkdir(pol.downloads_dir, 0700);
      const char *slash = strrchr(resp.final_url, '/');
      char fname[256] = "download.bin";
      if (slash && slash[1] != '\0') {
        size_t fi = 0;
        for (const char *p = slash + 1; *p && *p != '?' && *p != '#' && fi + 1 < sizeof(fname); ++p) {
          char c = *p;
          if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')
            fname[fi++] = c;
        }
        if (fi > 0)
          fname[fi] = '\0';
      }
      char full_path[1280];
      snprintf(full_path, sizeof(full_path), "%s/%s", pol.downloads_dir, fname);
      FILE *df = fopen(full_path, "wb");
      if (df) {
        fwrite(resp.body, 1, resp.body_len, df);
        fclose(df);
        nojs_record_download(resp.final_url, fname, full_path, (int64_t)resp.body_len);
      }
      char msg[1600];
      snprintf(msg, sizeof(msg),
               "Downloaded file (%zu bytes)\nContent-Type: %s\nSaved to: %s\nSource: %s",
               resp.body_len, resp.content_type, full_path, resp.final_url);
      pb_nojs_parse_plain(msg, strlen(msg), resp.final_url, &doc);
      snprintf(doc.title, sizeof(doc.title), "Downloaded: %.230s", fname);
    } else {
      pb_nojs_parse_plain((const char *)resp.body, resp.body_len,
                          resp.final_url, &doc);
    }
  }
  free(resp.body);

  pthread_mutex_lock(&t->mu);
  if (t->nav_gen == job->gen) {
    pb_nojs_doc_free(&t->doc);
    t->scroll_y = 0;
    t->state.loading = 0;
    t->state.https_upgrades += resp.upgraded_https;
    t->state.blocked_images += blocked_imgs;
    t->state.blocked_trackers += blocked_trk;
    t->state.blocked_local_requests += blocked_loc;
    t->state.stripped_tracking_params += stripped_q;
    snprintf(t->state.tls_version, sizeof(t->state.tls_version), "%s", resp.tls_version);
    snprintf(t->state.tls_cipher, sizeof(t->state.tls_cipher), "%s", resp.tls_cipher);
    snprintf(t->state.tls_subject, sizeof(t->state.tls_subject), "%s", resp.tls_subject);
    snprintf(t->state.tls_issuer, sizeof(t->state.tls_issuer), "%s", resp.tls_issuer);
    snprintf(t->state.tls_fingerprint, sizeof(t->state.tls_fingerprint), "%s", resp.tls_fingerprint);
    t->http_status = resp.status;
    if (ok) {
      t->doc = doc;
      t->has_doc = 1;
      t->error_msg[0] = '\0';
      if (view_source)
        snprintf(t->state.url, sizeof(t->state.url), "view-source:%.2030s", resp.final_url);
      else
        snprintf(t->state.url, sizeof(t->state.url), "%s", resp.final_url);
      snprintf(t->state.title, sizeof(t->state.title), "%s", doc.title);
      t->state.status[0] = '\0';
    } else {
      pb_nojs_doc_free(&doc);
      t->has_doc = 0;
      snprintf(t->error_msg, sizeof(t->error_msg), "%s",
               resp.error[0] ? resp.error : "Network error");
      snprintf(t->state.title, sizeof(t->state.title), "Load Error");
    }
    nojs_render_locked(t);
  } else {
    pb_nojs_doc_free(&doc);
  }
  pthread_mutex_unlock(&t->mu);

  nojs_tab_release(t);
  free(job);
  return NULL;
}

static void nojs_start_nav_locked(pb_engine_tab *t, const char *url,
                                  int push_history) {
  if (!t || !url || url[0] == '\0')
    return;
  t->focused_form = -1;
  t->form_text[0] = '\0';
  if (push_history) {
    if (t->hist_pos + 1 < t->hist_count)
      t->hist_count = t->hist_pos + 1;
    if (t->hist_count >= PB_NOJS_MAX_HIST) {
      memmove(t->history[0], t->history[1],
              (PB_NOJS_MAX_HIST - 1) * sizeof(t->history[0]));
      t->hist_count = PB_NOJS_MAX_HIST - 1;
    }
    snprintf(t->history[t->hist_count], sizeof(t->history[0]), "%s", url);
    t->hist_pos = t->hist_count++;
  }
  t->state.can_go_back = (t->hist_pos > 0) ? 1 : 0;
  t->state.can_go_forward = (t->hist_pos + 1 < t->hist_count) ? 1 : 0;

  char prev_url[2048];
  snprintf(prev_url, sizeof(prev_url), "%s", t->state.url);
  snprintf(t->state.url, sizeof(t->state.url), "%s", url);
  snprintf(t->state.title, sizeof(t->state.title), "Loading...");
  t->state.loading = 1;
  t->error_msg[0] = '\0';
  t->state.blocked_images = 0;
  t->state.blocked_trackers = 0;
  t->nav_gen++;
  nojs_render_locked(t);

  pb_nojs_load_job *job = (pb_nojs_load_job *)calloc(1, sizeof(pb_nojs_load_job));
  if (!job)
    return;
  nojs_tab_add_ref(t);
  job->tab = t;
  snprintf(job->url, sizeof(job->url), "%s", url);
  snprintf(job->referer, sizeof(job->referer), "%s", prev_url);
  job->gen = t->nav_gen;

  pthread_t th;
  if (pthread_create(&th, NULL, nojs_loader_thread, job) == 0) {
    pthread_detach(th);
  } else {
    nojs_tab_release(t);
    free(job);
  }
}

// ---- Public pb_engine_capi.h Implementation --------------------------------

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
  if (profile_dir && profile_dir[0] != '\0') {
    char fdir[PATH_MAX];
    snprintf(fdir, sizeof(fdir), "%s/filters", profile_dir);
    pb_fl_global_load_dir(fdir);
  }
  g_nojs_init = 1;
  return 1;
}

int pb_engine_is_persistent(void) { return 0; }
void pb_engine_shutdown(void) { g_nojs_init = 0; }
void pb_engine_pump(void) {}
int pb_engine_is_live(void) { return g_nojs_init ? 1 : 0; }

const char *pb_engine_backend_name(void) {
#if PB_ENABLE_TLS
  return "pb-nojs (Zero-JS C11 + OpenSSL)";
#else
  return "pb-nojs (Zero-JS C11 HTTP-only)";
#endif
}

void pb_engine_get_caps(pb_engine_caps *out_caps) {
  if (!out_caps)
    return;
  memset(out_caps, 0, sizeof(*out_caps));
  out_caps->flags = PB_CAP_LIVE_WEB | PB_CAP_IMAGE_FILTER | PB_CAP_CONTAINERS;
#if PB_ENABLE_TLS
  out_caps->flags |= PB_CAP_TLS;
#endif
#if defined(__ANDROID__)
  out_caps->flags |= PB_CAP_ANDROID_TARGET;
#endif
  snprintf(out_caps->engine_id, sizeof(out_caps->engine_id), "pb-nojs-1");
  snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
           "None (Zero-JS build)");
#if PB_ENABLE_TLS
  snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend),
#if defined(__ANDROID__)
           "OpenSSL + Android X509TrustManager"
#else
           "OpenSSL (TLS 1.2/1.3)"
#endif
  );
#else
  snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend),
           "None (HTTP only)");
#endif
}

int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count) {
  if (!out_items || max_count <= 0)
    return 0;
  pthread_mutex_lock(&g_nojs_dl_mu);
  int n = g_nojs_dl_count < max_count ? g_nojs_dl_count : max_count;
  for (int i = 0; i < n; ++i)
    out_items[i] = g_nojs_downloads[i];
  pthread_mutex_unlock(&g_nojs_dl_mu);
  return n;
}

void pb_engine_apply_policy(const pb_engine_policy *policy) {
  if (!policy)
    return;
  pthread_mutex_lock(&g_nojs_pol_mu);
  g_nojs_policy = *policy;
  g_nojs_policy.javascript_enabled = 0;
  pthread_mutex_unlock(&g_nojs_pol_mu);
}

void pb_engine_clear_cookies(const char *container_key) {
  pb_nojs_clear_cookies_jar(container_key);
}

void pb_engine_clear_cache(void) {
  pb_nojs_doh_clear_cache();
}

void pb_engine_rotate_fingerprint_seed(void) {
  static atomic_uint_fast64_t seq = 1;
  uint64_t s = ((uint64_t)time(NULL) * 0x9E3779B97F4A7C15ULL) ^
               ((uint64_t)atomic_fetch_add(&seq, 1) * 0xBF58476D1CE4E5B9ULL);
  pthread_mutex_lock(&g_nojs_pol_mu);
  g_nojs_policy.fingerprint_seed = s ? s : 1ULL;
  pthread_mutex_unlock(&g_nojs_pol_mu);
  pb_nojs_doh_clear_cache();
  pb_tls_tofu_clear();
}

int pb_engine_reload_filters(const char *filters_dir) {
  return (int)pb_fl_global_load_dir(filters_dir);
}

int pb_engine_filter_rule_count(void) {
  return (int)pb_fl_global_rule_count();
}

int pb_engine_get_audit_log(pb_engine_audit_entry *out_entries, int max_count) {
  return pb_nojs_audit_copy_recent(out_entries, max_count);
}

void pb_engine_clear_audit_log(void) {
  pb_nojs_audit_clear();
}

pb_engine_tab *pb_engine_tab_create(const char *url, int width, int height,
                                    const char *container_key) {
  pb_engine_tab *t = (pb_engine_tab *)calloc(1, sizeof(pb_engine_tab));
  if (!t)
    return NULL;
  pthread_mutex_init(&t->mu, NULL);
  atomic_init(&t->ref_count, 1);
  atomic_init(&t->alive, 1);
  t->width = width > 64 ? width : 800;
  t->height = height > 64 ? height : 600;
  t->zoom_percent = 100;
  t->hist_pos = -1;
  t->focused_form = -1;
  snprintf(t->container_key, sizeof(t->container_key), "%s",
           container_key ? container_key : "");

  pthread_mutex_lock(&t->mu);
  if (url && url[0] != '\0')
    nojs_start_nav_locked(t, url, 1);
  else
    nojs_render_locked(t);
  pthread_mutex_unlock(&t->mu);
  return t;
}

void pb_engine_tab_destroy(pb_engine_tab *tab) {
  if (!tab)
    return;
  atomic_store(&tab->alive, 0);
  nojs_tab_release(tab);
}

void pb_engine_tab_resize(pb_engine_tab *tab, int width, int height) {
  if (!tab || width <= 0 || height <= 0)
    return;
  pthread_mutex_lock(&tab->mu);
  if (tab->width != width || tab->height != height) {
    tab->width = width;
    tab->height = height;
    nojs_render_locked(tab);
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_set_background(pb_engine_tab *tab, int hidden, int freeze) {
  (void)tab;
  (void)hidden;
  (void)freeze;
}

void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url) {
  if (!tab || !url)
    return;
  pthread_mutex_lock(&tab->mu);
  nojs_start_nav_locked(tab, url, 1);
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_go_back(pb_engine_tab *tab) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  if (tab->hist_pos > 0) {
    tab->hist_pos--;
    char target[2048];
    snprintf(target, sizeof(target), "%s", tab->history[tab->hist_pos]);
    nojs_start_nav_locked(tab, target, 0);
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_go_forward(pb_engine_tab *tab) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  if (tab->hist_pos + 1 < tab->hist_count) {
    tab->hist_pos++;
    char target[2048];
    snprintf(target, sizeof(target), "%s", tab->history[tab->hist_pos]);
    nojs_start_nav_locked(tab, target, 0);
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_reload(pb_engine_tab *tab) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  if (tab->state.url[0] != '\0') {
    char target[2048];
    snprintf(target, sizeof(target), "%s", tab->state.url);
    nojs_start_nav_locked(tab, target, 0);
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_stop_load(pb_engine_tab *tab) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  tab->nav_gen++;
  tab->state.loading = 0;
  nojs_render_locked(tab);
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_copy(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_paste(pb_engine_tab *tab) { (void)tab; }
void pb_engine_tab_select_all(pb_engine_tab *tab) { (void)tab; }

void pb_engine_tab_set_zoom(pb_engine_tab *tab, int zoom_percent) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  tab->zoom_percent = zoom_percent < 50 ? 50 : (zoom_percent > 300 ? 300 : zoom_percent);
  nojs_render_locked(tab);
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_find(pb_engine_tab *tab, const char *query, int forward,
                        int match_case, int find_next) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  int same_query = (query && strcmp(tab->find_query, query) == 0 &&
                    tab->find_match_case == match_case);
  snprintf(tab->find_query, sizeof(tab->find_query), "%s", query ? query : "");
  tab->find_match_case = match_case;
  nojs_render_locked(tab);
  if (tab->state.find_count > 0) {
    if (find_next && same_query) {
      if (forward)
        tab->find_target_idx = (tab->find_target_idx + 1) % tab->state.find_count;
      else
        tab->find_target_idx = (tab->find_target_idx + tab->state.find_count - 1) %
                               tab->state.find_count;
    } else {
      tab->find_target_idx = 0;
    }
    tab->state.find_active = tab->find_target_idx + 1;
    if (tab->find_target_idx < tab->find_match_y_count) {
      int target_y = tab->find_match_y[tab->find_target_idx] - 90;
      tab->scroll_y = target_y > 0 ? target_y : 0;
      nojs_render_locked(tab);
      tab->state.find_active = tab->find_target_idx + 1;
    }
  } else {
    tab->find_target_idx = 0;
    tab->state.find_active = 0;
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_stop_find(pb_engine_tab *tab) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  tab->find_query[0] = '\0';
  tab->state.find_count = 0;
  tab->state.find_active = 0;
  nojs_render_locked(tab);
  pthread_mutex_unlock(&tab->mu);
}

static const char *nojs_hit_link_locked(const pb_engine_tab *t, int x, int y) {
  if (y < 30)
    return NULL;
  int dy = y + t->scroll_y;
  // Exact bounding box hit first.
  for (int i = 0; i < t->link_count; ++i) {
    const pb_nojs_hitlink *hl = &t->links[i];
    if (x >= hl->x0 && x <= hl->x1 && dy >= hl->y0 && dy <= hl->y1)
      return hl->href;
  }
  // Touch-friendly +-6px vertical slop fallback so tapping small links on
  // mobile screens reliably hits the intended anchor.
  for (int i = 0; i < t->link_count; ++i) {
    const pb_nojs_hitlink *hl = &t->links[i];
    if (x >= hl->x0 - 4 && x <= hl->x1 + 4 &&
        dy >= hl->y0 - 6 && dy <= hl->y1 + 6)
      return hl->href;
  }
  return NULL;
}

void pb_engine_tab_mouse_move(pb_engine_tab *tab, int x, int y, int leave) {
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  if (leave) {
    tab->drag_active = 0;
    tab->state.cursor_type = 0;
    tab->state.status[0] = '\0';
    pthread_mutex_unlock(&tab->mu);
    return;
  }
  if (tab->drag_active) {
    int total_dy = tab->drag_start_y - y;
    if (total_dy >= 8 || total_dy <= -8)
      tab->drag_moved = 1;
    int dy = tab->drag_last_y - y;
    if (dy != 0) {
      tab->drag_last_y = y;
      tab->scroll_y += dy;
      if (tab->scroll_y < 0) tab->scroll_y = 0;
      nojs_render_locked(tab);
    }
  }
  const char *href = nojs_hit_link_locked(tab, x, y);
  if (href) {
    tab->state.cursor_type = 1; // pointer
    snprintf(tab->state.status, sizeof(tab->state.status), "%s", href);
  } else {
    tab->state.cursor_type = 0;
    tab->state.status[0] = '\0';
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_mouse_button(pb_engine_tab *tab, int x, int y, int button,
                                int mouse_up, int click_count) {
  (void)click_count;
  if (!tab) return;
  pthread_mutex_lock(&tab->mu);
  if (button == 1) { // primary click / touch tap & drag scroll
    if (!mouse_up) {
      tab->drag_active = 1;
      tab->drag_start_y = y;
      tab->drag_last_y = y;
      tab->drag_moved = 0;
    } else {
      int was_drag = tab->drag_moved;
      tab->drag_active = 0;
      tab->drag_moved = 0;
      if (!was_drag) {
        // Check interactive GET form inputs first.
        int dy = y + tab->scroll_y;
        int hit_form = -1;
        for (int fi = 0; fi < tab->form_count; ++fi) {
          const pb_nojs_hitform *hf = &tab->forms[fi];
          if (x >= hf->x0 && x <= hf->x1 && dy >= hf->y0 && dy <= hf->y1) {
            hit_form = fi;
            break;
          }
        }
        if (hit_form >= 0) {
          if (tab->focused_form != hit_form) {
            tab->focused_form = hit_form;
            tab->form_text[0] = '\0';
          }
          nojs_render_locked(tab);
        } else {
          if (tab->focused_form >= 0) {
            tab->focused_form = -1;
            nojs_render_locked(tab);
          }
          const char *href = nojs_hit_link_locked(tab, x, y);
          if (href && href[0]) {
            char next[1024];
            snprintf(next, sizeof(next), "%s", href);
            nojs_start_nav_locked(tab, next, 1);
          }
        }
      }
    }
  } else if (button == 3 && !mouse_up) { // right-click context menu
    const char *href = nojs_hit_link_locked(tab, x, y);
    tab->state.ctx_x = x;
    tab->state.ctx_y = y;
    tab->state.ctx_is_editable = 0;
    tab->state.ctx_has_selection = 0;
    tab->state.ctx_selection[0] = '\0';
    snprintf(tab->state.ctx_link_url, sizeof(tab->state.ctx_link_url), "%s",
             href ? href : "");
    tab->state.context_menu_rev++;
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_mouse_wheel(pb_engine_tab *tab, int x, int y, int dx, int dy) {
  (void)x; (void)y; (void)dx;
  if (!tab || dy == 0) return;
  pthread_mutex_lock(&tab->mu);
  tab->scroll_y -= dy / 2;
  if (tab->scroll_y < 0) tab->scroll_y = 0;
  nojs_render_locked(tab);
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_key(pb_engine_tab *tab, int windows_vk, uint32_t mods,
                       int is_down) {
  (void)mods;
  if (!tab || !is_down) return;
  pthread_mutex_lock(&tab->mu);
  if (tab->focused_form >= 0 && tab->focused_form < tab->form_count) {
    if (windows_vk == 0x08) { // Backspace
      size_t n = strlen(tab->form_text);
      if (n > 0) {
        tab->form_text[n - 1] = '\0';
        nojs_render_locked(tab);
      }
      pthread_mutex_unlock(&tab->mu);
      return;
    } else if (windows_vk == 0x0D) { // Enter -> submit GET form
      char submit_url[2048];
      const pb_nojs_hitform *hf = &tab->forms[tab->focused_form];
      pb_engine_policy pol = nojs_snapshot_policy();
      if (pb_net_is_mixed_form_action(tab->state.url, hf->action, &pol)) {
        pb_nojs_audit_record("mixed-form", hf->action);
        tab->state.blocked_trackers++;
        snprintf(tab->state.status, sizeof(tab->state.status),
                 "Blocked insecure HTTPS -> HTTP form submission");
        tab->focused_form = -1;
        nojs_render_locked(tab);
      } else if (pb_nojs_build_form_get_url_ex(hf->action, hf->hidden_query,
                                               hf->name, tab->form_text,
                                               submit_url,
                                               sizeof(submit_url))) {
        tab->focused_form = -1;
        tab->form_text[0] = '\0';
        nojs_start_nav_locked(tab, submit_url, 1);
      }
      pthread_mutex_unlock(&tab->mu);
      return;
    } else if (windows_vk == 0x1B) { // Escape -> blur
      tab->focused_form = -1;
      nojs_render_locked(tab);
      pthread_mutex_unlock(&tab->mu);
      return;
    }
  }
  int step = 0;
  if (windows_vk == 0x26) step = -48;        // Up
  else if (windows_vk == 0x28) step = 48;    // Down
  else if (windows_vk == 0x21) step = -(tab->height - 60); // PageUp
  else if (windows_vk == 0x22) step = (tab->height - 60);  // PageDown
  else if (windows_vk == 0x24) { tab->scroll_y = 0; nojs_render_locked(tab); }
  else if (windows_vk == 0x23) { tab->scroll_y = tab->content_h; nojs_render_locked(tab); }
  if (step != 0) {
    tab->scroll_y += step;
    if (tab->scroll_y < 0) tab->scroll_y = 0;
    nojs_render_locked(tab);
  }
  pthread_mutex_unlock(&tab->mu);
}

void pb_engine_tab_char(pb_engine_tab *tab, uint32_t codepoint) {
  if (!tab || codepoint < 0x20u || codepoint == 0x7Fu || codepoint > 0x7Eu)
    return;
  pthread_mutex_lock(&tab->mu);
  if (tab->focused_form >= 0 && tab->focused_form < tab->form_count) {
    size_t n = strlen(tab->form_text);
    if (n + 1 < sizeof(tab->form_text)) {
      tab->form_text[n] = (char)codepoint;
      tab->form_text[n + 1] = '\0';
      nojs_render_locked(tab);
    }
  }
  pthread_mutex_unlock(&tab->mu);
}

int pb_engine_tab_poll(pb_engine_tab *tab, pb_engine_tab_state *out_state) {
  if (!tab || !out_state) return 0;
  pthread_mutex_lock(&tab->mu);
  *out_state = tab->state;
  pthread_mutex_unlock(&tab->mu);
  return 1;
}

int pb_engine_tab_copy_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                            size_t dst_bytes, int *out_w, int *out_h,
                            uint64_t *out_rev) {
  if (!tab || !dst_rgba) return 0;
  pthread_mutex_lock(&tab->mu);
  size_t need = (size_t)tab->state.width * (size_t)tab->state.height * 4u;
  if (!tab->rgba || need == 0 || need > dst_bytes) {
    pthread_mutex_unlock(&tab->mu);
    return 0;
  }
  memcpy(dst_rgba, tab->rgba, need);
  if (out_w) *out_w = tab->state.width;
  if (out_h) *out_h = tab->state.height;
  if (out_rev) *out_rev = tab->state.frame_rev;
  pthread_mutex_unlock(&tab->mu);
  return 1;
}

int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                                    size_t dst_bytes, int *out_w, int *out_h,
                                    uint64_t *out_rev) {
  (void)tab; (void)dst_rgba; (void)dst_bytes; (void)out_w; (void)out_h; (void)out_rev;
  return 0;
}

void pb_engine_tab_set_app_id(pb_engine_tab *tab, uint64_t app_tab_id) {
  if (tab) tab->app_tab_id = app_tab_id;
}

// Extensions are cleanly disabled in the Zero-JS backend.
int pb_engine_ext_install(const char *s, char *u, size_t uc, char *e, size_t ec) {
  (void)s;
  if (u && uc) u[0] = '\0';
  if (e && ec) snprintf(e, ec, "Extensions require a JS engine (this is a Zero-JS build)");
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
