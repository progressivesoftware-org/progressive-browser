// SPDX-License-Identifier: AGPL-3.0-only
// pb_ext_cef.h: CEF 150 pure-C11 Firefox WebExtension execution engine
// included by cef_capi.c:
//  - moz-extension:// custom scheme handler (auto-injecting browser.* shim)
//  - renderer-process V8 IPC bridge (window.__pbExtIPC -> CefProcessMessage)
//  - hidden OSR background hosts for MV2 scripts/pages & MV3 service workers
//  - capability-scoped content script + CSS injection (document_start/end/idle)
//  - live browser.* IPC dispatcher (storage, tabs, runtime, action, DNR, etc.)
//  - non-blocking RV_CONTINUE_ASYNC webRequest interception with 250ms guard
#ifndef PB_EXT_CEF_H
#define PB_EXT_CEF_H

#include "pb_ext_shim.h"
#include "pb_ext_store.h"

// Forward declarations of helpers defined in cef_capi.c before this header.
static void set_cef_string(cef_string_t *dst, const char *utf8);
static void copy_cef_string_to_buf(const cef_string_t *src, char *dst,
                                   size_t dst_size);
static cef_browser_t *acquire_browser(pb_engine_tab *tab);

// ---- Live tab registry (so tabs.sendMessage / executeScript find tabs) -----

#define PB_EXT_MAX_LIVE_TABS 64
static pthread_mutex_t g_live_tabs_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_engine_tab *g_live_tabs[PB_EXT_MAX_LIVE_TABS] = {NULL};
static uint64_t g_live_tab_ids[PB_EXT_MAX_LIVE_TABS] = {0};
static int g_live_tab_count = 0;

static pb_engine_tab *g_ext_popup_tab = NULL;

static void pb_ext_register_live_tab(pb_engine_tab *tab) {
  if (!tab)
    return;
  pthread_mutex_lock(&g_live_tabs_mu);
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == tab) {
      pthread_mutex_unlock(&g_live_tabs_mu);
      return;
    }
  }
  if (g_live_tab_count < PB_EXT_MAX_LIVE_TABS) {
    g_live_tabs[g_live_tab_count] = tab;
    g_live_tab_ids[g_live_tab_count] = 0;
    g_live_tab_count++;
  }
  pthread_mutex_unlock(&g_live_tabs_mu);
}

static void pb_ext_unregister_live_tab(pb_engine_tab *tab) {
  if (!tab)
    return;
  pthread_mutex_lock(&g_live_tabs_mu);
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == tab) {
      g_live_tabs[i] = g_live_tabs[g_live_tab_count - 1];
      g_live_tab_ids[i] = g_live_tab_ids[g_live_tab_count - 1];
      g_live_tab_count--;
      break;
    }
  }
  pthread_mutex_unlock(&g_live_tabs_mu);
}

void pb_engine_tab_set_app_id(pb_engine_tab *tab, uint64_t app_tab_id) {
  if (!tab)
    return;
  pthread_mutex_lock(&g_live_tabs_mu);
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == tab) {
      g_live_tab_ids[i] = app_tab_id;
      break;
    }
  }
  pthread_mutex_unlock(&g_live_tabs_mu);
}

static cef_browser_t *pb_ext_acquire_tab_browser(int64_t app_tab_id) {
  cef_browser_t *b = NULL;
  pthread_mutex_lock(&g_live_tabs_mu);
  pb_engine_tab *found = NULL;
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == g_ext_popup_tab)
      continue;
    if (app_tab_id <= 0 || (int64_t)g_live_tab_ids[i] == app_tab_id) {
      found = g_live_tabs[i];
      if (app_tab_id > 0)
        break;
    }
  }
  if (found)
    b = acquire_browser(found);
  pthread_mutex_unlock(&g_live_tabs_mu);
  return b;
}

static void pb_ext_exec_js_on_browser(cef_browser_t *browser, const char *js,
                                      const char *src_url) {
  if (!browser || !js || js[0] == '\0')
    return;
  cef_frame_t *frame = browser->get_main_frame(browser);
  if (!frame)
    return;
  cef_string_t code_s = {0}, url_s = {0};
  set_cef_string(&code_s, js);
  set_cef_string(&url_s, src_url ? src_url : "moz-extension://pb-bridge");
  frame->execute_java_script(frame, &code_s, &url_s, 0);
  cef_string_clear(&code_s);
  cef_string_clear(&url_s);
  frame->base.release(&frame->base);
}

// ---- Renderer-process V8 IPC handler (window.__pbExtIPC) -------------------

static void CEF_CALLBACK v8h_add_ref(cef_base_ref_counted_t *s) { (void)s; }
static int CEF_CALLBACK v8h_release(cef_base_ref_counted_t *s) {
  (void)s;
  return 0;
}
static int CEF_CALLBACK v8h_has_one(cef_base_ref_counted_t *s) {
  (void)s;
  return 1;
}
static int CEF_CALLBACK v8h_has_any(cef_base_ref_counted_t *s) {
  (void)s;
  return 1;
}

static int CEF_CALLBACK v8_ipc_execute(cef_v8_handler_t *self,
                                       const cef_string_t *name,
                                       cef_v8_value_t *object,
                                       size_t argumentsCount,
                                       cef_v8_value_t *const *arguments,
                                       cef_v8_value_t **retval,
                                       cef_string_t *exception) {
  (void)self;
  (void)name;
  (void)exception;
  int handled = 0;
  if (argumentsCount >= 5) {
    cef_v8_context_t *ctx = cef_v8_context_get_current_context();
    if (ctx) {
      cef_frame_t *frame = ctx->get_frame(ctx);
      if (frame) {
        cef_string_t msg_name = {0};
        set_cef_string(&msg_name, "pb_ext_ipc");
        cef_process_message_t *msg = cef_process_message_create(&msg_name);
        cef_string_clear(&msg_name);
        if (msg) {
          cef_list_value_t *list = msg->get_argument_list(msg);
          if (list) {
            list->set_size(list, 5);
            for (size_t i = 0; i < 5; ++i) {
              if (arguments[i] && arguments[i]->is_string(arguments[i])) {
                cef_string_userfree_t s =
                    arguments[i]->get_string_value(arguments[i]);
                list->set_string(list, i, s);
                if (s)
                  cef_string_userfree_free(s);
              } else {
                cef_string_t empty = {0};
                list->set_string(list, i, &empty);
              }
            }
            list->base.release(&list->base);
          }
          frame->send_process_message(frame, PID_BROWSER, msg);
          handled = 1;
        }
        frame->base.release(&frame->base);
      }
      ctx->base.release(&ctx->base);
    }
  }
  if (retval)
    *retval = cef_v8_value_create_bool(handled ? 1 : 0);
  for (size_t i = 0; i < argumentsCount; ++i) {
    if (arguments[i])
      arguments[i]->base.release(&arguments[i]->base);
  }
  if (object)
    object->base.release(&object->base);
  return 1;
}

static cef_v8_handler_t g_v8_ipc_handler = {
    .base = {
        .size = sizeof(cef_v8_handler_t),
        .add_ref = v8h_add_ref,
        .release = v8h_release,
        .has_one_ref = v8h_has_one,
        .has_at_least_one_ref = v8h_has_any,
    },
    .execute = v8_ipc_execute,
};

static void CEF_CALLBACK rph_on_context_created(
    cef_render_process_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_v8_context_t *context) {
  (void)self;
  if (frame && context) {
    cef_string_userfree_t u = frame->get_url(frame);
    char url[256] = "";
    copy_cef_string_to_buf(u, url, sizeof(url));
    if (u)
      cef_string_userfree_free(u);
    if (strncmp(url, "moz-extension://", 16) == 0 ||
        strncmp(url, "https://", 8) == 0 || strncmp(url, "http://", 7) == 0 ||
        strncmp(url, "file://", 7) == 0) {
      cef_v8_value_t *global = context->get_global(context);
      if (global) {
        cef_string_t fn_name = {0};
        set_cef_string(&fn_name, "__pbExtIPC");
        cef_v8_value_t *fn =
            cef_v8_value_create_function(&fn_name, &g_v8_ipc_handler);
        if (fn) {
          global->set_value_bykey(global, &fn_name, fn,
                                  V8_PROPERTY_ATTRIBUTE_NONE);
        }
        cef_string_clear(&fn_name);
        global->base.release(&global->base);
      }
    }
  }
  if (context)
    context->base.release(&context->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
}

static cef_render_process_handler_t g_render_process_handler = {
    .base = {
        .size = sizeof(cef_render_process_handler_t),
        .add_ref = v8h_add_ref,
        .release = v8h_release,
        .has_one_ref = v8h_has_one,
        .has_at_least_one_ref = v8h_has_any,
    },
    .on_context_created = rph_on_context_created,
};

// ---- moz-extension:// Custom Scheme Handler --------------------------------

typedef struct pb_ext_mem_res {
  cef_resource_handler_t base;
  atomic_int ref_count;
  uint8_t *data;
  size_t len;
  size_t off;
  int status_code;
  char mime[96];
} pb_ext_mem_res;

static void CEF_CALLBACK ext_res_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_mem_res *)s)->ref_count, 1);
}
static int CEF_CALLBACK ext_res_release(cef_base_ref_counted_t *s) {
  pb_ext_mem_res *r = (pb_ext_mem_res *)s;
  if (atomic_fetch_sub(&r->ref_count, 1) == 1) {
    free(r->data);
    free(r);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK ext_res_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_mem_res *)s)->ref_count) == 1;
}
static int CEF_CALLBACK ext_res_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_mem_res *)s)->ref_count) > 0;
}

static int CEF_CALLBACK ext_res_open(cef_resource_handler_t *self,
                                     cef_request_t *request,
                                     int *handle_request,
                                     cef_callback_t *callback) {
  (void)self;
  if (handle_request)
    *handle_request = 1;
  if (callback)
    callback->base.release(&callback->base);
  if (request)
    request->base.release(&request->base);
  return 1;
}

static void CEF_CALLBACK ext_res_get_headers(cef_resource_handler_t *self,
                                             cef_response_t *response,
                                             int64_t *response_length,
                                             cef_string_t *redirectUrl) {
  pb_ext_mem_res *r = (pb_ext_mem_res *)self;
  (void)redirectUrl;
  if (response) {
    response->set_status(response, r->status_code);
    cef_string_t st = {0}, mt = {0}, hk = {0}, hv = {0};
    set_cef_string(&st, r->status_code == 200 ? "OK" : "Not Found");
    set_cef_string(&mt, r->mime);
    response->set_status_text(response, &st);
    response->set_mime_type(response, &mt);
    set_cef_string(&hk, "Access-Control-Allow-Origin");
    set_cef_string(&hv, "*");
    response->set_header_by_name(response, &hk, &hv, 1);
    cef_string_clear(&st);
    cef_string_clear(&mt);
    cef_string_clear(&hk);
    cef_string_clear(&hv);
    response->base.release(&response->base);
  }
  if (response_length)
    *response_length = (int64_t)r->len;
}

static int CEF_CALLBACK ext_res_read(cef_resource_handler_t *self,
                                     void *data_out, int bytes_to_read,
                                     int *bytes_read,
                                     cef_resource_read_callback_t *callback) {
  pb_ext_mem_res *r = (pb_ext_mem_res *)self;
  if (callback)
    callback->base.release(&callback->base);
  if (!data_out || bytes_to_read <= 0 || r->off >= r->len) {
    if (bytes_read)
      *bytes_read = 0;
    return 0;
  }
  size_t avail = r->len - r->off;
  size_t take = (size_t)bytes_to_read < avail ? (size_t)bytes_to_read : avail;
  memcpy(data_out, r->data + r->off, take);
  r->off += take;
  if (bytes_read)
    *bytes_read = (int)take;
  return 1;
}

static void CEF_CALLBACK ext_res_cancel(cef_resource_handler_t *self) {
  (void)self;
}

static const char *pb_ext_guess_mime(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot)
    return "application/octet-stream";
  if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)
    return "text/html";
  if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0)
    return "application/javascript";
  if (strcasecmp(dot, ".css") == 0)
    return "text/css";
  if (strcasecmp(dot, ".json") == 0)
    return "application/json";
  if (strcasecmp(dot, ".svg") == 0)
    return "image/svg+xml";
  if (strcasecmp(dot, ".png") == 0)
    return "image/png";
  if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0)
    return "image/jpeg";
  if (strcasecmp(dot, ".gif") == 0)
    return "image/gif";
  if (strcasecmp(dot, ".webp") == 0)
    return "image/webp";
  if (strcasecmp(dot, ".wasm") == 0)
    return "application/wasm";
  if (strcasecmp(dot, ".woff2") == 0)
    return "font/woff2";
  if (strcasecmp(dot, ".txt") == 0)
    return "text/plain";
  return "application/octet-stream";
}

static char *pb_ext_load_locales_text(const char *ext_dir,
                                      const char *def_locale) {
  char lpath[PATH_MAX + 64];
  char *txt = NULL;
  if (def_locale && def_locale[0]) {
    snprintf(lpath, sizeof(lpath), "%s/_locales/%s/messages.json", ext_dir,
             def_locale);
    txt = pb_ext_read_file_text(lpath, NULL);
  }
  if (!txt) {
    snprintf(lpath, sizeof(lpath), "%s/_locales/en/messages.json", ext_dir);
    txt = pb_ext_read_file_text(lpath, NULL);
  }
  if (!txt) {
    txt = (char *)malloc(3);
    if (txt)
      memcpy(txt, "{}", 3);
  }
  return txt;
}

static uint8_t *pb_ext_inject_shim_into_html(const uint8_t *raw, size_t raw_len,
                                             size_t *out_len) {
  static const char kTag[] = "<script src=\"/__pb_ext_shim.js\"></script>";
  size_t tag_len = sizeof(kTag) - 1;
  uint8_t *out = (uint8_t *)malloc(raw_len + tag_len + 1);
  if (!out)
    return NULL;
  // Insert immediately after <head...> if present, else at start of document.
  size_t insert_at = 0;
  for (size_t i = 0; i + 5 < raw_len; ++i) {
    if (raw[i] == '<' &&
        (raw[i + 1] == 'h' || raw[i + 1] == 'H') &&
        (raw[i + 2] == 'e' || raw[i + 2] == 'E') &&
        (raw[i + 3] == 'a' || raw[i + 3] == 'A') &&
        (raw[i + 4] == 'd' || raw[i + 4] == 'D') &&
        (raw[i + 5] == '>' || raw[i + 5] == ' ' || raw[i + 5] == '\t' ||
         raw[i + 5] == '\n')) {
      for (size_t j = i + 5; j < raw_len; ++j) {
        if (raw[j] == '>') {
          insert_at = j + 1;
          break;
        }
      }
      break;
    }
  }
  if (insert_at > 0)
    memcpy(out, raw, insert_at);
  memcpy(out + insert_at, kTag, tag_len);
  memcpy(out + insert_at + tag_len, raw + insert_at, raw_len - insert_at);
  out[raw_len + tag_len] = '\0';
  *out_len = raw_len + tag_len;
  return out;
}

static cef_resource_handler_t *CEF_CALLBACK moz_ext_factory_create(
    cef_scheme_handler_factory_t *self, cef_browser_t *browser,
    cef_frame_t *frame, const cef_string_t *scheme_name,
    cef_request_t *request) {
  (void)self;
  (void)scheme_name;
  char url[2048] = "";
  if (request) {
    cef_string_userfree_t u = request->get_url(request);
    copy_cef_string_to_buf(u, url, sizeof(url));
    if (u)
      cef_string_userfree_free(u);
    request->base.release(&request->base);
  }
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);

  pb_ext_mem_res *res = (pb_ext_mem_res *)calloc(1, sizeof(pb_ext_mem_res));
  if (!res)
    return NULL;
  atomic_init(&res->ref_count, 1);
  res->base.base.size = sizeof(cef_resource_handler_t);
  res->base.base.add_ref = ext_res_add_ref;
  res->base.base.release = ext_res_release;
  res->base.base.has_one_ref = ext_res_has_one;
  res->base.base.has_at_least_one_ref = ext_res_has_any;
  res->base.open = ext_res_open;
  res->base.get_response_headers = ext_res_get_headers;
  res->base.read = ext_res_read;
  res->base.cancel = ext_res_cancel;
  res->status_code = 404;
  snprintf(res->mime, sizeof(res->mime), "text/plain");

  // Parse moz-extension://<uuid>/<relpath>
  if (strncmp(url, "moz-extension://", 16) != 0)
    return &res->base;
  const char *host = url + 16;
  const char *slash = strchr(host, '/');
  if (!slash)
    return &res->base;
  char uuid[64] = "";
  size_t ulen = (size_t)(slash - host);
  if (ulen == 0 || ulen >= sizeof(uuid))
    return &res->base;
  memcpy(uuid, host, ulen);
  uuid[ulen] = '\0';

  const char *rel_start = slash + 1;
  const char *rel_end = rel_start;
  while (*rel_end && *rel_end != '?' && *rel_end != '#')
    rel_end++;
  char rel[512] = "";
  size_t rlen = (size_t)(rel_end - rel_start);
  if (rlen >= sizeof(rel))
    return &res->base;
  memcpy(rel, rel_start, rlen);
  rel[rlen] = '\0';

  // Snapshot matching extension record safely (heap-allocated because
  // pb_ext_manifest holds up to PB_EXT_MAX_DNR_RULES rules — Critique #84).
  pb_ext_manifest *mcopy =
      (pb_ext_manifest *)calloc(1, sizeof(pb_ext_manifest));
  if (!mcopy)
    return &res->base;
  char tok_copy[33] = "";
  int found = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0) {
    *mcopy = g_ext_reg.items[idx].manifest;
    snprintf(tok_copy, sizeof(tok_copy), "%s", g_ext_reg.items[idx].cs_token);
    found = 1;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (!found) {
    free(mcopy);
    return &res->base;
  }

  // Virtual file 1: /__pb_ext_shim.js (Firefox browser.* + chrome.* bridge)
  if (strcmp(rel, "__pb_ext_shim.js") == 0) {
    char mpath[PATH_MAX + 32];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", mcopy->dir);
    char *mtxt = pb_ext_read_file_text(mpath, NULL);
    char *ltxt = pb_ext_load_locales_text(mcopy->dir, mcopy->default_locale);
    pb_engine_policy pol = snapshot_policy();
    char lang[32] = "en-US";
    if (pol.accept_languages[0] != '\0') {
      const char *comma = strchr(pol.accept_languages, ',');
      size_t n = comma ? (size_t)(comma - pol.accept_languages)
                       : strlen(pol.accept_languages);
      if (n > 0 && n < sizeof(lang)) {
        memcpy(lang, pol.accept_languages, n);
        lang[n] = '\0';
      }
    }
    size_t slen = 0;
    char *js = pb_ext_build_priv_shim_js(mcopy->uuid, mcopy->gecko_id, tok_copy,
                                         mtxt, ltxt, lang, &slen);
    free(mtxt);
    free(ltxt);
    free(mcopy);
    if (js) {
      res->data = (uint8_t *)js;
      res->len = slen;
      res->status_code = 200;
      snprintf(res->mime, sizeof(res->mime), "application/javascript");
    }
    return &res->base;
  }

  // Virtual file 2: /_generated_background_page.html (MV2 scripts / MV3 worker)
  if (strcmp(rel, "_generated_background_page.html") == 0) {
    pb_sbuf html;
    pb_sbuf_init(&html, 512);
    pb_sbuf_append(&html, "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                          "<script src=\"/__pb_ext_shim.js\"></script></head><body>\n");
    const char *tattr = mcopy->background_is_module ? " type=\"module\"" : "";
    for (int i = 0; i < mcopy->background_script_count; ++i) {
      const char *s = mcopy->background_scripts[i];
      pb_sbuf_append(&html, "<script");
      pb_sbuf_append(&html, tattr);
      pb_sbuf_append(&html, " src=\"/");
      pb_sbuf_append(&html, s[0] == '/' ? (s + 1) : s);
      pb_sbuf_append(&html, "\"></script>\n");
    }
    if (mcopy->background_service_worker[0] != '\0') {
      const char *s = mcopy->background_service_worker;
      pb_sbuf_append(&html, "<script");
      pb_sbuf_append(&html, tattr);
      pb_sbuf_append(&html, " src=\"/");
      pb_sbuf_append(&html, s[0] == '/' ? (s + 1) : s);
      pb_sbuf_append(&html, "\"></script>\n");
    }
    pb_sbuf_append(&html, "</body></html>\n");
    free(mcopy);
    res->data = (uint8_t *)html.data;
    res->len = html.len;
    res->status_code = 200;
    snprintf(res->mime, sizeof(res->mime), "text/html");
    return &res->base;
  }

  if (!pb_zip_is_safe_relpath(rel)) {
    free(mcopy);
    return &res->base;
  }

  char fpath[PATH_MAX + 520];
  snprintf(fpath, sizeof(fpath), "%s/%s", mcopy->dir, rel);
  free(mcopy);
  FILE *f = fopen(fpath, "rb");
  if (!f)
    return &res->base;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return &res->base;
  }
  long fsz = ftell(f);
  if (fsz < 0 || fsz > 16 * 1024 * 1024) {
    fclose(f);
    return &res->base;
  }
  rewind(f);
  uint8_t *raw = (uint8_t *)malloc((size_t)fsz + 1);
  if (!raw) {
    fclose(f);
    return &res->base;
  }
  size_t got = fread(raw, 1, (size_t)fsz, f);
  fclose(f);
  raw[got] = '\0';

  const char *mime = pb_ext_guess_mime(rel);
  if (strcmp(mime, "text/html") == 0) {
    size_t inj_len = 0;
    uint8_t *inj = pb_ext_inject_shim_into_html(raw, got, &inj_len);
    free(raw);
    if (inj) {
      res->data = inj;
      res->len = inj_len;
      res->status_code = 200;
      snprintf(res->mime, sizeof(res->mime), "text/html");
    }
  } else {
    res->data = raw;
    res->len = got;
    res->status_code = 200;
    snprintf(res->mime, sizeof(res->mime), "%s", mime);
  }
  return &res->base;
}

static cef_scheme_handler_factory_t g_moz_ext_scheme_factory = {
    .base = {
        .size = sizeof(cef_scheme_handler_factory_t),
        .add_ref = v8h_add_ref,
        .release = v8h_release,
        .has_one_ref = v8h_has_one,
        .has_at_least_one_ref = v8h_has_any,
    },
    .create = moz_ext_factory_create,
};

// ---- Hidden OSR Background Host per Enabled Firefox Extension --------------

typedef struct pb_ext_bg_host pb_ext_bg_host;
typedef struct pb_bg_client_wrap {
  cef_client_t base;
  pb_ext_bg_host *owner;
} pb_bg_client_wrap;
typedef struct pb_bg_render_wrap {
  cef_render_handler_t base;
  pb_ext_bg_host *owner;
} pb_bg_render_wrap;
typedef struct pb_bg_life_wrap {
  cef_life_span_handler_t base;
  pb_ext_bg_host *owner;
} pb_bg_life_wrap;

struct pb_ext_bg_host {
  atomic_int ref_count;
  pthread_mutex_t mu;
  char uuid[64];
  pb_bg_client_wrap client;
  pb_bg_render_wrap render;
  pb_bg_life_wrap lifespan;
  cef_browser_t *browser;
};

static int pb_ext_handle_ipc(cef_browser_t *browser, cef_frame_t *frame,
                             cef_process_message_t *message);

static void bg_add_ref(pb_ext_bg_host *h) {
  atomic_fetch_add(&h->ref_count, 1);
}
static int bg_release(pb_ext_bg_host *h) {
  if (atomic_fetch_sub(&h->ref_count, 1) == 1) {
    pthread_mutex_destroy(&h->mu);
    free(h);
    return 1;
  }
  return 0;
}

#define DEFINE_BG_REFS(pfx, wt)                                                \
  static void CEF_CALLBACK pfx##_add_ref(cef_base_ref_counted_t *s) {          \
    bg_add_ref(((wt *)s)->owner);                                              \
  }                                                                            \
  static int CEF_CALLBACK pfx##_release(cef_base_ref_counted_t *s) {           \
    return bg_release(((wt *)s)->owner);                                       \
  }                                                                            \
  static int CEF_CALLBACK pfx##_has_one(cef_base_ref_counted_t *s) {           \
    return atomic_load(&((wt *)s)->owner->ref_count) == 1;                     \
  }                                                                            \
  static int CEF_CALLBACK pfx##_has_any(cef_base_ref_counted_t *s) {           \
    return atomic_load(&((wt *)s)->owner->ref_count) > 0;                      \
  }

DEFINE_BG_REFS(bgc, pb_bg_client_wrap)
DEFINE_BG_REFS(bgr, pb_bg_render_wrap)
DEFINE_BG_REFS(bgl, pb_bg_life_wrap)

static void CEF_CALLBACK bg_get_view_rect(cef_render_handler_t *self,
                                          cef_browser_t *browser,
                                          cef_rect_t *rect) {
  (void)self;
  if (rect) {
    rect->x = 0; rect->y = 0; rect->width = 16; rect->height = 16;
  }
  if (browser)
    browser->base.release(&browser->base);
}
static void CEF_CALLBACK bg_on_paint(cef_render_handler_t *self,
                                     cef_browser_t *browser,
                                     cef_paint_element_type_t type,
                                     size_t dirtyRectsCount,
                                     const cef_rect_t *dirtyRects,
                                     const void *buffer, int width,
                                     int height) {
  (void)self; (void)type; (void)dirtyRectsCount; (void)dirtyRects;
  (void)buffer; (void)width; (void)height;
  if (browser)
    browser->base.release(&browser->base);
}
static void CEF_CALLBACK bg_on_after_created(cef_life_span_handler_t *self,
                                             cef_browser_t *browser) {
  pb_ext_bg_host *h = ((pb_bg_life_wrap *)self)->owner;
  pthread_mutex_lock(&h->mu);
  if (h->browser)
    h->browser->base.release(&h->browser->base);
  h->browser = browser;
  pthread_mutex_unlock(&h->mu);
}
static void CEF_CALLBACK bg_on_before_close(cef_life_span_handler_t *self,
                                            cef_browser_t *browser) {
  pb_ext_bg_host *h = ((pb_bg_life_wrap *)self)->owner;
  pthread_mutex_lock(&h->mu);
  if (h->browser) {
    h->browser->base.release(&h->browser->base);
    h->browser = NULL;
  }
  pthread_mutex_unlock(&h->mu);
  if (browser)
    browser->base.release(&browser->base);
}
static cef_render_handler_t *CEF_CALLBACK
bg_get_render(cef_client_t *self) {
  pb_ext_bg_host *h = ((pb_bg_client_wrap *)self)->owner;
  bg_add_ref(h);
  return &h->render.base;
}
static cef_life_span_handler_t *CEF_CALLBACK
bg_get_lifespan(cef_client_t *self) {
  pb_ext_bg_host *h = ((pb_bg_client_wrap *)self)->owner;
  bg_add_ref(h);
  return &h->lifespan.base;
}
static int CEF_CALLBACK bg_on_proc_msg(cef_client_t *self,
                                       cef_browser_t *browser,
                                       cef_frame_t *frame,
                                       cef_process_id_t source_process,
                                       cef_process_message_t *message) {
  (void)self;
  (void)source_process;
  int handled = pb_ext_handle_ipc(browser, frame, message);
  if (message)
    message->base.release(&message->base);
  if (frame)
    frame->base.release(&frame->base);
  if (browser)
    browser->base.release(&browser->base);
  return handled;
}

static cef_browser_t *pb_ext_acquire_bg_browser(const char *uuid) {
  cef_browser_t *b = NULL;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0 && g_ext_reg.items[idx].enabled &&
      g_ext_reg.items[idx].bg_host) {
    pb_ext_bg_host *h = (pb_ext_bg_host *)g_ext_reg.items[idx].bg_host;
    pthread_mutex_lock(&h->mu);
    if (h->browser) {
      b = h->browser;
      b->base.add_ref(&b->base);
    }
    pthread_mutex_unlock(&h->mu);
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  return b;
}

static void pb_ext_stop_bg_host_locked(pb_ext_record *rec) {
  if (!rec || !rec->bg_host)
    return;
  pb_ext_bg_host *h = (pb_ext_bg_host *)rec->bg_host;
  rec->bg_host = NULL;
  rec->bg_running = 0;
  rec->wr_hook_count = 0;
  pthread_mutex_lock(&h->mu);
  cef_browser_t *b = h->browser;
  if (b)
    b->base.add_ref(&b->base);
  pthread_mutex_unlock(&h->mu);
  if (b) {
    cef_browser_host_t *host = b->get_host(b);
    if (host) {
      host->close_browser(host, 1);
      host->base.release(&host->base);
    }
    b->base.release(&b->base);
  }
  bg_release(h);
}

static void pb_ext_start_bg_host_for_uuid(const char *uuid) {
  if (!g_initialized || !uuid || uuid[0] == '\0')
    return;
  char bg_url[512] = "";
  char origin[128] = "";
  int needs_bg = 0;

  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0) {
    pb_ext_record *r = &g_ext_reg.items[idx];
    if (r->bg_host)
      pb_ext_stop_bg_host_locked(r);
    if (r->enabled) {
      snprintf(origin, sizeof(origin), "moz-extension://%s", r->manifest.uuid);
      if (r->manifest.background_page[0] != '\0') {
        const char *p = r->manifest.background_page;
        snprintf(bg_url, sizeof(bg_url), "moz-extension://%s/%s",
                 r->manifest.uuid, p[0] == '/' ? (p + 1) : p);
        needs_bg = 1;
      } else if (r->manifest.background_script_count > 0 ||
                 r->manifest.background_service_worker[0] != '\0') {
        snprintf(bg_url, sizeof(bg_url),
                 "moz-extension://%s/_generated_background_page.html",
                 r->manifest.uuid);
        needs_bg = 1;
      }
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);

  if (origin[0] != '\0') {
    cef_string_t src = {0}, p_https = {0}, p_http = {0}, empty = {0};
    set_cef_string(&src, origin);
    set_cef_string(&p_https, "https");
    set_cef_string(&p_http, "http");
    cef_add_cross_origin_whitelist_entry(&src, &p_https, &empty, 1);
    cef_add_cross_origin_whitelist_entry(&src, &p_http, &empty, 1);
    cef_string_clear(&src);
    cef_string_clear(&p_https);
    cef_string_clear(&p_http);
  }
  if (!needs_bg)
    return;

  pb_ext_bg_host *h = (pb_ext_bg_host *)calloc(1, sizeof(pb_ext_bg_host));
  if (!h)
    return;
  atomic_init(&h->ref_count, 1);
  pthread_mutex_init(&h->mu, NULL);
  snprintf(h->uuid, sizeof(h->uuid), "%s", uuid);

  h->client.owner = h;
  h->client.base.base.size = sizeof(cef_client_t);
  h->client.base.base.add_ref = bgc_add_ref;
  h->client.base.base.release = bgc_release;
  h->client.base.base.has_one_ref = bgc_has_one;
  h->client.base.base.has_at_least_one_ref = bgc_has_any;
  h->client.base.get_render_handler = bg_get_render;
  h->client.base.get_life_span_handler = bg_get_lifespan;
  h->client.base.on_process_message_received = bg_on_proc_msg;

  h->render.owner = h;
  h->render.base.base.size = sizeof(cef_render_handler_t);
  h->render.base.base.add_ref = bgr_add_ref;
  h->render.base.base.release = bgr_release;
  h->render.base.base.has_one_ref = bgr_has_one;
  h->render.base.base.has_at_least_one_ref = bgr_has_any;
  h->render.base.get_view_rect = bg_get_view_rect;
  h->render.base.on_paint = bg_on_paint;

  h->lifespan.owner = h;
  h->lifespan.base.base.size = sizeof(cef_life_span_handler_t);
  h->lifespan.base.base.add_ref = bgl_add_ref;
  h->lifespan.base.base.release = bgl_release;
  h->lifespan.base.base.has_one_ref = bgl_has_one;
  h->lifespan.base.base.has_at_least_one_ref = bgl_has_any;
  h->lifespan.base.on_after_created = bg_on_after_created;
  h->lifespan.base.on_before_close = bg_on_before_close;

  cef_window_info_t wi = {0};
  wi.size = sizeof(cef_window_info_t);
  wi.windowless_rendering_enabled = 1;
  wi.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  cef_browser_settings_t bs = {0};
  bs.size = sizeof(cef_browser_settings_t);
  bs.windowless_frame_rate = 10;
  bs.javascript = STATE_ENABLED;

  cef_string_t url_s = {0};
  set_cef_string(&url_s, bg_url);
  bg_add_ref(h);
  cef_browser_t *created = cef_browser_host_create_browser_sync(
      &wi, &h->client.base, &url_s, &bs, NULL, NULL);
  cef_string_clear(&url_s);
  if (!created) {
    bg_release(h);
    bg_release(h);
    return;
  }
  created->base.release(&created->base);

  pthread_mutex_lock(&g_ext_reg.mu);
  idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0 && g_ext_reg.items[idx].enabled) {
    g_ext_reg.items[idx].bg_host = h;
    g_ext_reg.items[idx].bg_running = 1;
  } else {
    pthread_mutex_unlock(&g_ext_reg.mu);
    bg_release(h);
    return;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
}

static void pb_ext_start_all_bg_hosts(void) {
  char uuids[PB_EXT_MAX_LOADED][64];
  int n = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    if (g_ext_reg.items[i].enabled) {
      snprintf(uuids[n++], 64, "%s", g_ext_reg.items[i].manifest.uuid);
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  for (int i = 0; i < n; ++i)
    pb_ext_start_bg_host_for_uuid(uuids[i]);
}

static void pb_ext_shutdown_all(void) {
  if (g_ext_popup_tab) {
    pb_engine_tab_destroy(g_ext_popup_tab);
    g_ext_popup_tab = NULL;
  }
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    pb_ext_stop_bg_host_locked(&g_ext_reg.items[i]);
    pb_ext_record_free_dyn_locked(&g_ext_reg.items[i]);
    free(g_ext_reg.items[i].icon_rgba);
    g_ext_reg.items[i].icon_rgba = NULL;
  }
  free(g_ext_reg.tabs_json);
  g_ext_reg.tabs_json = NULL;
  free(g_ext_reg.bookmarks_json);
  g_ext_reg.bookmarks_json = NULL;
  free(g_ext_reg.history_json);
  g_ext_reg.history_json = NULL;
  if (g_ext_reg.ephemeral && g_ext_reg.root_dir[0] != '\0')
    pb_zip_remove_dir_recursive(g_ext_reg.root_dir, 0);
  pthread_mutex_unlock(&g_ext_reg.mu);
}

// ---- Tab ID + HTTP Header Map JSON Helpers ---------------------------------

static int64_t pb_ext_tab_app_id(pb_engine_tab *tab) {
  if (!tab)
    return -1;
  int64_t id = 1;
  pthread_mutex_lock(&g_live_tabs_mu);
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == tab && g_live_tab_ids[i] > 0) {
      id = (int64_t)g_live_tab_ids[i];
      break;
    }
  }
  pthread_mutex_unlock(&g_live_tabs_mu);
  return id;
}

static void pb_ext_append_header_map_json(pb_sbuf *sb,
                                          cef_string_multimap_t map) {
  pb_sbuf_append(sb, "[");
  if (map) {
    size_t cnt = cef_string_multimap_size(map);
    if (cnt > 64u)
      cnt = 64u;
    int first = 1;
    for (size_t i = 0; i < cnt; ++i) {
      cef_string_t k = {0}, v = {0};
      if (cef_string_multimap_key(map, i, &k) &&
          cef_string_multimap_value(map, i, &v)) {
        char kbuf[128] = "", vbuf[512] = "";
        copy_cef_string_to_buf(&k, kbuf, sizeof(kbuf));
        copy_cef_string_to_buf(&v, vbuf, sizeof(vbuf));
        if (kbuf[0] != '\0') {
          if (!first)
            pb_sbuf_append(sb, ",");
          first = 0;
          pb_sbuf_append(sb, "{\"name\":");
          pb_sbuf_append_json_str(sb, kbuf);
          pb_sbuf_append(sb, ",\"value\":");
          pb_sbuf_append_json_str(sb, vbuf);
          pb_sbuf_append(sb, "}");
        }
      }
      cef_string_clear(&k);
      cef_string_clear(&v);
    }
  }
  pb_sbuf_append(sb, "]");
}

// ---- Async Blocking webRequest Interception (TID_IO <-> TID_UI) ------------
// Critique #84: raised concurrent webRequest & StreamFilter limits 4x.
#define PB_EXT_MAX_PENDING_WR 128

typedef struct pb_ext_wr_slot {
  atomic_int state; // 0=free, 1=waiting, 2=done
  uint64_t id;
  uint64_t cef_req_id;
  char ext_uuid[64];
  char event_name[32];
  cef_request_t *request;
  cef_callback_t *callback;
  pb_engine_tab *tab;
} pb_ext_wr_slot;

typedef struct pb_ext_task {
  cef_task_t base;
  atomic_int ref_count;
  int kind; // 1=dispatch_ui, 2=resolve_io, 3=timeout_io, 4=async_ui
  int slot_idx;
  uint64_t req_id;
  char ext_uuid[64];
  char *payload; // JS string (kind 1/4) or decision JSON (kind 2)
} pb_ext_task;

static pb_ext_task *pb_ext_make_task(int kind, int slot_idx, uint64_t req_id,
                                     const char *uuid, const char *payload);

// ---- Gecko webRequest.filterResponseData (StreamFilter via CEF ResponseFilter)
#define PB_EXT_MAX_STREAM_FILTERS 64
#define PB_EXT_SF_MAX_BYTES (4u * 1024u * 1024u)

typedef struct pb_ext_sf_slot {
  int in_use;
  uint64_t cef_req_id;
  char wr_req_id[64];
  char ext_uuid[64];
  int done;
  int disconnect;
  uint8_t *out_data;
  size_t out_len;
  pthread_cond_t cond;
} pb_ext_sf_slot;

static pthread_mutex_t g_sf_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_ext_sf_slot g_sf_slots[PB_EXT_MAX_STREAM_FILTERS];
static int g_sf_conds_init = 0;

static void pb_ext_sf_ensure_init_locked(void) {
  if (!g_sf_conds_init) {
    for (int i = 0; i < PB_EXT_MAX_STREAM_FILTERS; ++i)
      pthread_cond_init(&g_sf_slots[i].cond, NULL);
    g_sf_conds_init = 1;
  }
}

typedef struct pb_ext_stream_filter {
  cef_response_filter_t base;
  atomic_int ref_count;
  int sf_idx;
  uint64_t cef_req_id;
  char wr_req_id[64];
  char ext_uuid[64];
  uint8_t *in_buf;
  size_t in_len;
  size_t in_cap;
  int pass_through;
  int dispatched;
  uint8_t *drain_buf;
  size_t drain_len;
  size_t drain_pos;
  int drain_owns_buf;
} pb_ext_stream_filter;

static void CEF_CALLBACK sf_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_stream_filter *)s)->ref_count, 1);
}
static int CEF_CALLBACK sf_release(cef_base_ref_counted_t *s) {
  pb_ext_stream_filter *f = (pb_ext_stream_filter *)s;
  if (atomic_fetch_sub(&f->ref_count, 1) == 1) {
    if (f->sf_idx >= 0 && f->sf_idx < PB_EXT_MAX_STREAM_FILTERS) {
      pthread_mutex_lock(&g_sf_mu);
      if (g_sf_slots[f->sf_idx].in_use &&
          g_sf_slots[f->sf_idx].cef_req_id == f->cef_req_id) {
        free(g_sf_slots[f->sf_idx].out_data);
        g_sf_slots[f->sf_idx].out_data = NULL;
        g_sf_slots[f->sf_idx].out_len = 0;
        g_sf_slots[f->sf_idx].in_use = 0;
      }
      pthread_mutex_unlock(&g_sf_mu);
    }
    if (f->drain_owns_buf && f->drain_buf && f->drain_buf != f->in_buf)
      free(f->drain_buf);
    free(f->in_buf);
    free(f);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK sf_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_stream_filter *)s)->ref_count) == 1;
}
static int CEF_CALLBACK sf_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_stream_filter *)s)->ref_count) > 0;
}
static int CEF_CALLBACK sf_init_filter(cef_response_filter_t *s) {
  (void)s;
  return 1;
}

static cef_response_filter_status_t CEF_CALLBACK sf_filter(
    cef_response_filter_t *s, void *data_in, size_t data_in_size,
    size_t *data_in_read, void *data_out, size_t data_out_size,
    size_t *data_out_written) {
  pb_ext_stream_filter *f = (pb_ext_stream_filter *)s;
  if (data_in_read) *data_in_read = 0;
  if (data_out_written) *data_out_written = 0;

  if (f->pass_through) {
    if (data_in && data_in_size > 0 && data_out && data_out_size > 0) {
      size_t n = data_in_size < data_out_size ? data_in_size : data_out_size;
      memcpy(data_out, data_in, n);
      if (data_in_read) *data_in_read = n;
      if (data_out_written) *data_out_written = n;
      return n < data_in_size ? RESPONSE_FILTER_NEED_MORE_DATA
                              : RESPONSE_FILTER_DONE;
    }
    return RESPONSE_FILTER_DONE;
  }

  if (data_in && data_in_size > 0) {
    if (f->in_len + data_in_size > PB_EXT_SF_MAX_BYTES) {
      f->pass_through = 1;
      size_t n = data_in_size < data_out_size ? data_in_size : data_out_size;
      if (data_out && n > 0)
        memcpy(data_out, data_in, n);
      if (data_in_read) *data_in_read = n;
      if (data_out_written) *data_out_written = n;
      return RESPONSE_FILTER_NEED_MORE_DATA;
    }
    if (f->in_len + data_in_size > f->in_cap) {
      size_t nc = f->in_cap ? f->in_cap * 2u : 16384u;
      while (nc < f->in_len + data_in_size)
        nc *= 2u;
      uint8_t *nb = (uint8_t *)realloc(f->in_buf, nc);
      if (!nb) {
        f->pass_through = 1;
        return RESPONSE_FILTER_DONE;
      }
      f->in_buf = nb;
      f->in_cap = nc;
    }
    memcpy(f->in_buf + f->in_len, data_in, data_in_size);
    f->in_len += data_in_size;
    if (data_in_read) *data_in_read = data_in_size;
    if (data_out_written) *data_out_written = 0;
    return RESPONSE_FILTER_NEED_MORE_DATA;
  }

  if (!f->dispatched) {
    f->dispatched = 1;
    char *b64 = pb_base64_encode(f->in_buf ? f->in_buf : (const uint8_t *)"",
                                 f->in_len, NULL);
    if (b64) {
      pb_sbuf js;
      pb_sbuf_init(&js, strlen(b64) + 256);
      pb_sbuf_append(&js,
                     "if(window.__pbExtStreamFilterDeliver)"
                     "window.__pbExtStreamFilterDeliver(");
      pb_sbuf_append_json_str(&js, f->ext_uuid);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_str(&js, f->wr_req_id);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_str(&js, b64);
      pb_sbuf_append(&js, ");");
      free(b64);
      pb_ext_task *ui_t = pb_ext_make_task(4, -1, 0, f->ext_uuid, js.data);
      pb_sbuf_free(&js);
      if (ui_t)
        cef_post_task(TID_UI, &ui_t->base);

      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      ts.tv_nsec += 350000000L;
      if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
      }
      pthread_mutex_lock(&g_sf_mu);
      pb_ext_sf_slot *sl = &g_sf_slots[f->sf_idx];
      while (sl->in_use && sl->cef_req_id == f->cef_req_id && !sl->done) {
        if (pthread_cond_timedwait(&sl->cond, &g_sf_mu, &ts) != 0)
          break;
      }
      if (sl->in_use && sl->cef_req_id == f->cef_req_id && sl->done &&
          !sl->disconnect && sl->out_data != NULL) {
        f->drain_buf = sl->out_data;
        f->drain_len = sl->out_len;
        f->drain_owns_buf = 1;
        sl->out_data = NULL;
        sl->out_len = 0;
        pthread_mutex_lock(&g_ext_reg.mu);
        int ridx = pb_ext_reg_find_locked(f->ext_uuid);
        if (ridx >= 0)
          g_ext_reg.items[ridx].filter_count++;
        pthread_mutex_unlock(&g_ext_reg.mu);
      } else {
        f->drain_buf = f->in_buf;
        f->drain_len = f->in_len;
        f->drain_owns_buf = 0;
      }
      pthread_mutex_unlock(&g_sf_mu);
    } else {
      f->drain_buf = f->in_buf;
      f->drain_len = f->in_len;
      f->drain_owns_buf = 0;
    }
  }

  if (f->drain_pos < f->drain_len && data_out && data_out_size > 0) {
    size_t rem = f->drain_len - f->drain_pos;
    size_t n = rem < data_out_size ? rem : data_out_size;
    memcpy(data_out, f->drain_buf + f->drain_pos, n);
    f->drain_pos += n;
    if (data_out_written) *data_out_written = n;
    return (f->drain_pos < f->drain_len) ? RESPONSE_FILTER_NEED_MORE_DATA
                                         : RESPONSE_FILTER_DONE;
  }
  return RESPONSE_FILTER_DONE;
}

static cef_response_filter_t *
pb_ext_get_stream_filter(cef_request_t *request, cef_response_t *response) {
  (void)response;
  if (!request)
    return NULL;
  uint64_t cid = request->get_identifier(request);
  if (cid == 0)
    return NULL;
  int found = -1;
  char wr_id[64] = "";
  char uuid[64] = "";
  pthread_mutex_lock(&g_sf_mu);
  pb_ext_sf_ensure_init_locked();
  for (int i = 0; i < PB_EXT_MAX_STREAM_FILTERS; ++i) {
    if (g_sf_slots[i].in_use && g_sf_slots[i].cef_req_id == cid) {
      found = i;
      snprintf(wr_id, sizeof(wr_id), "%s", g_sf_slots[i].wr_req_id);
      snprintf(uuid, sizeof(uuid), "%s", g_sf_slots[i].ext_uuid);
      break;
    }
  }
  pthread_mutex_unlock(&g_sf_mu);
  if (found < 0)
    return NULL;

  pb_ext_stream_filter *f =
      (pb_ext_stream_filter *)calloc(1, sizeof(pb_ext_stream_filter));
  if (!f)
    return NULL;
  atomic_init(&f->ref_count, 1);
  f->base.base.size = sizeof(cef_response_filter_t);
  f->base.base.add_ref = sf_add_ref;
  f->base.base.release = sf_release;
  f->base.base.has_one_ref = sf_has_one;
  f->base.base.has_at_least_one_ref = sf_has_any;
  f->base.init_filter = sf_init_filter;
  f->base.filter = sf_filter;
  f->sf_idx = found;
  f->cef_req_id = cid;
  snprintf(f->wr_req_id, sizeof(f->wr_req_id), "%s", wr_id);
  snprintf(f->ext_uuid, sizeof(f->ext_uuid), "%s", uuid);
  return &f->base;
}

static pb_ext_wr_slot g_wr_slots[PB_EXT_MAX_PENDING_WR];
static atomic_uint_fast64_t g_wr_next_id = 1;

static void CEF_CALLBACK ext_task_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_task *)s)->ref_count, 1);
}
static int CEF_CALLBACK ext_task_release(cef_base_ref_counted_t *s) {
  pb_ext_task *t = (pb_ext_task *)s;
  if (atomic_fetch_sub(&t->ref_count, 1) == 1) {
    free(t->payload);
    free(t);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK ext_task_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_task *)s)->ref_count) == 1;
}
static int CEF_CALLBACK ext_task_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_task *)s)->ref_count) > 0;
}

static void pb_ext_wr_complete_on_io(int slot_idx, uint64_t req_id,
                                     const char *decision_json) {
  if (slot_idx < 0 || slot_idx >= PB_EXT_MAX_PENDING_WR)
    return;
  pb_ext_wr_slot *slot = &g_wr_slots[slot_idx];
  if (slot->id != req_id)
    return;
  int expected = 1;
  if (!atomic_compare_exchange_strong(&slot->state, &expected, 2))
    return;

  int cancel = 0;
  if (decision_json && decision_json[0] != '\0') {
    pb_json *dec = pb_json_parse(decision_json, strlen(decision_json));
    if (dec && dec->type == PB_J_OBJ) {
      const pb_json *jc = pb_json_get(dec, "cancel");
      if (jc && jc->type == PB_J_BOOL && jc->bval) {
        cancel = 1;
      } else {
        const char *redir = pb_json_str(pb_json_get(dec, "redirectUrl"));
        if (redir && redir[0] != '\0' && slot->request) {
          cef_string_t rs = {0};
          set_cef_string(&rs, redir);
          slot->request->set_url(slot->request, &rs);
          cef_string_clear(&rs);
        }
        const pb_json *hdrs = pb_json_get(dec, "requestHeaders");
        if (hdrs && hdrs->type == PB_J_ARR && slot->request) {
          cef_string_multimap_t nmap = cef_string_multimap_alloc();
          if (nmap) {
            for (size_t i = 0; i < hdrs->item_count; ++i) {
              const char *hn = pb_json_str(pb_json_get(hdrs->items[i], "name"));
              const char *hv = pb_json_str(pb_json_get(hdrs->items[i], "value"));
              if (hn && hn[0] != '\0') {
                if (strcasecmp(hn, "Referer") == 0) {
                  cef_string_t rv = {0};
                  set_cef_string(&rv, hv ? hv : "");
                  slot->request->set_referrer(
                      slot->request, hv && hv[0] ? &rv : NULL,
                      hv && hv[0] ? REFERRER_POLICY_DEFAULT
                                  : REFERRER_POLICY_NO_REFERRER);
                  cef_string_clear(&rv);
                } else {
                  cef_string_t ks = {0}, vs = {0};
                  set_cef_string(&ks, hn);
                  set_cef_string(&vs, hv ? hv : "");
                  cef_string_multimap_append(nmap, &ks, &vs);
                  cef_string_clear(&ks);
                  cef_string_clear(&vs);
                }
              }
            }
            slot->request->set_header_map(slot->request, nmap);
            cef_string_multimap_free(nmap);
          }
        }
      }
    }
    pb_json_free(dec);
  }

  if (cancel) {
    pthread_mutex_lock(&g_ext_reg.mu);
    int idx = pb_ext_reg_find_locked(slot->ext_uuid);
    if (idx >= 0)
      g_ext_reg.items[idx].blocked_count++;
    pthread_mutex_unlock(&g_ext_reg.mu);
    if (slot->tab) {
      pthread_mutex_lock(&slot->tab->mu);
      slot->tab->state.blocked_trackers++;
      pthread_mutex_unlock(&slot->tab->mu);
    }
    if (slot->callback)
      slot->callback->cancel(slot->callback);
  } else {
    if (slot->callback)
      slot->callback->cont(slot->callback);
  }

  if (slot->callback)
    slot->callback->base.release(&slot->callback->base);
  if (slot->request)
    slot->request->base.release(&slot->request->base);
  if (slot->tab)
    tab_release(slot->tab);
  slot->callback = NULL;
  slot->request = NULL;
  slot->tab = NULL;
  atomic_store(&slot->state, 0);
}

static void CEF_CALLBACK ext_task_execute(cef_task_t *self) {
  pb_ext_task *t = (pb_ext_task *)self;
  if (t->kind == 1) {
    cef_browser_t *bg = pb_ext_acquire_bg_browser(t->ext_uuid);
    if (bg && t->payload) {
      pb_ext_exec_js_on_browser(bg, t->payload, "moz-extension://wr-dispatch");
      bg->base.release(&bg->base);
    } else {
      // Background disappeared; fail-open immediately on IO thread.
      pb_ext_task *io_t = (pb_ext_task *)calloc(1, sizeof(pb_ext_task));
      if (io_t) {
        atomic_init(&io_t->ref_count, 1);
        io_t->base.base.size = sizeof(cef_task_t);
        io_t->base.base.add_ref = ext_task_add_ref;
        io_t->base.base.release = ext_task_release;
        io_t->base.base.has_one_ref = ext_task_has_one;
        io_t->base.base.has_at_least_one_ref = ext_task_has_any;
        io_t->base.execute = ext_task_execute;
        io_t->kind = 3;
        io_t->slot_idx = t->slot_idx;
        io_t->req_id = t->req_id;
        cef_post_task(TID_IO, &io_t->base);
      }
    }
  } else if (t->kind == 2) {
    pb_ext_wr_complete_on_io(t->slot_idx, t->req_id, t->payload);
  } else if (t->kind == 3) {
    pb_ext_wr_complete_on_io(t->slot_idx, t->req_id, NULL);
  } else if (t->kind == 4) {
    cef_browser_t *bg = pb_ext_acquire_bg_browser(t->ext_uuid);
    if (bg && t->payload) {
      pb_ext_exec_js_on_browser(bg, t->payload, "moz-extension://wr-async");
      bg->base.release(&bg->base);
    }
  }
}

static pb_ext_task *pb_ext_make_task(int kind, int slot_idx, uint64_t req_id,
                                     const char *uuid, const char *payload) {
  pb_ext_task *t = (pb_ext_task *)calloc(1, sizeof(pb_ext_task));
  if (!t)
    return NULL;
  atomic_init(&t->ref_count, 1);
  t->base.base.size = sizeof(cef_task_t);
  t->base.base.add_ref = ext_task_add_ref;
  t->base.base.release = ext_task_release;
  t->base.base.has_one_ref = ext_task_has_one;
  t->base.base.has_at_least_one_ref = ext_task_has_any;
  t->base.execute = ext_task_execute;
  t->kind = kind;
  t->slot_idx = slot_idx;
  t->req_id = req_id;
  if (uuid)
    snprintf(t->ext_uuid, sizeof(t->ext_uuid), "%s", uuid);
  if (payload) {
    size_t n = strlen(payload);
    t->payload = (char *)malloc(n + 1);
    if (t->payload)
      memcpy(t->payload, payload, n + 1);
  }
  return t;
}

static const char *pb_ext_rtype_name(cef_resource_type_t rt) {
  switch (rt) {
  case RT_MAIN_FRAME: return "main_frame";
  case RT_SUB_FRAME: return "sub_frame";
  case RT_STYLESHEET: return "stylesheet";
  case RT_SCRIPT: return "script";
  case RT_IMAGE: return "image";
  case RT_FONT_RESOURCE: return "font";
  case RT_OBJECT: return "object";
  case RT_XHR: return "xmlhttprequest";
  case RT_PING: return "ping";
  case RT_MEDIA: return "media";
  default: return "other";
  }
}

// Evaluates installed extensions' native DNR rules (sync) and blocking
// webRequest listeners (async RV_CONTINUE_ASYNC). Returns RV_CONTINUE,
// RV_CANCEL, or RV_CONTINUE_ASYNC.
static cef_return_value_t pb_ext_intercept_resource_load(
    pb_engine_tab *tab, cef_request_t *request, cef_callback_t *callback,
    const char *url_buf, cef_resource_type_t rtype) {
  if (!url_buf || strncmp(url_buf, "moz-extension://", 16) == 0 ||
      strncmp(url_buf, "about:", 6) == 0)
    return RV_CONTINUE;

  const char *rtype_s = pb_ext_rtype_name(rtype);
  char matched_uuid[64] = "";
  char matched_event[32] = "";
  char dnr_redir[512] = "";
  int dnr_action = 0;

  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    pb_ext_record *r = &g_ext_reg.items[i];
    if (!r->enabled)
      continue;
    if (r->manifest.dnr_rule_count > 0 && dnr_action == 0) {
      int a = pb_ext_eval_dnr_rules(r->manifest.dnr_rules,
                                    r->manifest.dnr_rule_count, url_buf,
                                    dnr_redir, sizeof(dnr_redir));
      if (a == PB_DNR_BLOCK) {
        r->blocked_count++;
        dnr_action = PB_DNR_BLOCK;
        break;
      } else if (a == PB_DNR_REDIRECT && dnr_redir[0] != '\0') {
        dnr_action = PB_DNR_REDIRECT;
        break;
      }
    }
    if (matched_uuid[0] == '\0' && r->bg_running && r->wr_hook_count > 0) {
      for (int h = 0; h < r->wr_hook_count; ++h) {
        if (pb_ext_wr_hook_matches(&r->wr_hooks[h], "onBeforeRequest", url_buf,
                                   rtype_s)) {
          snprintf(matched_uuid, sizeof(matched_uuid), "%s", r->manifest.uuid);
          snprintf(matched_event, sizeof(matched_event), "onBeforeRequest");
          break;
        }
        if (pb_ext_wr_hook_matches(&r->wr_hooks[h], "onBeforeSendHeaders",
                                   url_buf, rtype_s)) {
          snprintf(matched_uuid, sizeof(matched_uuid), "%s", r->manifest.uuid);
          snprintf(matched_event, sizeof(matched_event), "onBeforeSendHeaders");
          break;
        }
      }
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);

  if (dnr_action == PB_DNR_BLOCK) {
    if (tab) {
      pthread_mutex_lock(&tab->mu);
      tab->state.blocked_trackers++;
      pthread_mutex_unlock(&tab->mu);
    }
    return RV_CANCEL;
  }
  if (dnr_action == PB_DNR_REDIRECT && request) {
    cef_string_t rs = {0};
    set_cef_string(&rs, dnr_redir);
    request->set_url(request, &rs);
    cef_string_clear(&rs);
    return RV_CONTINUE;
  }

  if (matched_uuid[0] != '\0' && request && callback) {
    int slot_idx = -1;
    for (int s = 0; s < PB_EXT_MAX_PENDING_WR; ++s) {
      int expected = 0;
      if (atomic_compare_exchange_strong(&g_wr_slots[s].state, &expected, 1)) {
        slot_idx = s;
        break;
      }
    }
    if (slot_idx >= 0) {
      uint64_t wr_id = atomic_fetch_add(&g_wr_next_id, 1);
      pb_ext_wr_slot *slot = &g_wr_slots[slot_idx];
      slot->id = wr_id;
      slot->cef_req_id = request->get_identifier(request);
      snprintf(slot->ext_uuid, sizeof(slot->ext_uuid), "%s", matched_uuid);
      snprintf(slot->event_name, sizeof(slot->event_name), "%s", matched_event);
      request->base.add_ref(&request->base);
      callback->base.add_ref(&callback->base);
      if (tab)
        tab_add_ref(tab);
      slot->request = request;
      slot->callback = callback;
      slot->tab = tab;

      char method_buf[32] = "GET";
      cef_string_userfree_t ms = request->get_method(request);
      copy_cef_string_to_buf(ms, method_buf, sizeof(method_buf));
      if (ms)
        cef_string_userfree_free(ms);

      cef_string_multimap_t hmap = cef_string_multimap_alloc();
      if (hmap)
        request->get_header_map(request, hmap);
      int64_t tid = pb_ext_tab_app_id(tab);

      pb_sbuf js;
      pb_sbuf_init(&js, 1024);
      char idbuf[64], tidbuf[32];
      snprintf(idbuf, sizeof(idbuf), "%d:%llu", slot_idx,
               (unsigned long long)wr_id);
      snprintf(tidbuf, sizeof(tidbuf), "%lld", (long long)tid);
      pb_sbuf_append(&js, "if(window.__pbExtHandleWebRequest)window.__pbExtHandleWebRequest(");
      pb_sbuf_append_json_str(&js, matched_uuid);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_str(&js, matched_event);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_str(&js, idbuf);
      pb_sbuf_append(&js, ",{requestId:");
      pb_sbuf_append_json_str(&js, idbuf);
      pb_sbuf_append(&js, ",url:");
      pb_sbuf_append_json_str(&js, url_buf);
      pb_sbuf_append(&js, ",method:");
      pb_sbuf_append_json_str(&js, method_buf);
      pb_sbuf_append(&js, ",type:");
      pb_sbuf_append_json_str(&js, rtype_s);
      pb_sbuf_append(&js, ",tabId:");
      pb_sbuf_append(&js, tidbuf);
      pb_sbuf_append(&js, ",frameId:0,requestHeaders:");
      pb_ext_append_header_map_json(&js, hmap);
      pb_sbuf_append(&js, "});");
      if (hmap)
        cef_string_multimap_free(hmap);

      pb_ext_task *ui_t =
          pb_ext_make_task(1, slot_idx, wr_id, matched_uuid, js.data);
      pb_sbuf_free(&js);
      pb_ext_task *to_t =
          pb_ext_make_task(3, slot_idx, wr_id, matched_uuid, NULL);
      if (ui_t && to_t) {
        cef_post_task(TID_UI, &ui_t->base);
        cef_post_delayed_task(TID_IO, &to_t->base, 250);
        return RV_CONTINUE_ASYNC;
      }
      if (ui_t)
        ui_t->base.base.release(&ui_t->base.base);
      if (to_t)
        to_t->base.base.release(&to_t->base.base);
      pb_ext_wr_complete_on_io(slot_idx, wr_id, NULL);
    }
  }
  return RV_CONTINUE;
}

static void pb_ext_on_resource_response(pb_engine_tab *tab,
                                        cef_request_t *request,
                                        cef_response_t *response) {
  if (!request || !response)
    return;
  cef_string_userfree_t u = request->get_url(request);
  char url_buf[2048] = "";
  copy_cef_string_to_buf(u, url_buf, sizeof(url_buf));
  if (u)
    cef_string_userfree_free(u);
  if (url_buf[0] == '\0' || strncmp(url_buf, "moz-extension://", 16) == 0)
    return;
  const char *rtype_s = pb_ext_rtype_name(request->get_resource_type(request));

  char uuids[PB_EXT_MAX_LOADED][64];
  int n = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    const pb_ext_record *r = &g_ext_reg.items[i];
    if (!r->enabled || !r->bg_running)
      continue;
    for (int h = 0; h < r->wr_hook_count; ++h) {
      if (pb_ext_wr_hook_matches_ex(&r->wr_hooks[h], "onHeadersReceived",
                                    url_buf, rtype_s, 0)) {
        snprintf(uuids[n++], 64, "%s", r->manifest.uuid);
        break;
      }
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (n == 0)
    return;

  int status = response->get_status(response);
  cef_string_multimap_t rmap = cef_string_multimap_alloc();
  if (rmap)
    response->get_header_map(response, rmap);
  int64_t tid = pb_ext_tab_app_id(tab);
  uint64_t cid = request->get_identifier(request);

  for (int i = 0; i < n; ++i) {
    pb_sbuf js;
    pb_sbuf_init(&js, 1024);
    char numbuf[64];
    pb_sbuf_append(&js, "if(window.__pbExtDispatch)window.__pbExtDispatch(");
    pb_sbuf_append_json_str(&js, uuids[i]);
    pb_sbuf_append(&js, ",'webRequest.onHeadersReceived',[{requestId:");
    snprintf(numbuf, sizeof(numbuf), "r%llu", (unsigned long long)cid);
    pb_sbuf_append_json_str(&js, numbuf);
    pb_sbuf_append(&js, ",url:");
    pb_sbuf_append_json_str(&js, url_buf);
    pb_sbuf_append(&js, ",type:");
    pb_sbuf_append_json_str(&js, rtype_s);
    snprintf(numbuf, sizeof(numbuf), ",tabId:%lld,statusCode:%d,responseHeaders:",
             (long long)tid, status);
    pb_sbuf_append(&js, numbuf);
    pb_ext_append_header_map_json(&js, rmap);
    pb_sbuf_append(&js, "}]);");
    pb_ext_task *ui_t = pb_ext_make_task(4, -1, 0, uuids[i], js.data);
    pb_sbuf_free(&js);
    if (ui_t)
      cef_post_task(TID_UI, &ui_t->base);
  }
  if (rmap)
    cef_string_multimap_free(rmap);
}

static void pb_ext_on_resource_load_complete(pb_engine_tab *tab,
                                             cef_request_t *request,
                                             cef_response_t *response,
                                             cef_urlrequest_status_t status) {
  if (!request)
    return;
  cef_string_userfree_t u = request->get_url(request);
  char url_buf[2048] = "";
  copy_cef_string_to_buf(u, url_buf, sizeof(url_buf));
  if (u)
    cef_string_userfree_free(u);
  if (url_buf[0] == '\0' || strncmp(url_buf, "moz-extension://", 16) == 0)
    return;
  const char *rtype_s = pb_ext_rtype_name(request->get_resource_type(request));
  const char *ev_name =
      (status == UR_SUCCESS) ? "onCompleted" : "onErrorOccurred";

  char uuids[PB_EXT_MAX_LOADED][64];
  int n = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    const pb_ext_record *r = &g_ext_reg.items[i];
    if (!r->enabled || !r->bg_running)
      continue;
    for (int h = 0; h < r->wr_hook_count; ++h) {
      if (pb_ext_wr_hook_matches_ex(&r->wr_hooks[h], ev_name, url_buf, rtype_s,
                                    0)) {
        snprintf(uuids[n++], 64, "%s", r->manifest.uuid);
        break;
      }
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (n == 0)
    return;

  int code = response ? response->get_status(response) : 0;
  int64_t tid = pb_ext_tab_app_id(tab);
  char ev_full[64];
  snprintf(ev_full, sizeof(ev_full), "webRequest.%s", ev_name);
  for (int i = 0; i < n; ++i) {
    pb_sbuf js;
    pb_sbuf_init(&js, 512);
    char numbuf[64];
    pb_sbuf_append(&js, "if(window.__pbExtDispatch)window.__pbExtDispatch(");
    pb_sbuf_append_json_str(&js, uuids[i]);
    pb_sbuf_append(&js, ",");
    pb_sbuf_append_json_str(&js, ev_full);
    pb_sbuf_append(&js, ",[{url:");
    pb_sbuf_append_json_str(&js, url_buf);
    pb_sbuf_append(&js, ",type:");
    pb_sbuf_append_json_str(&js, rtype_s);
    snprintf(numbuf, sizeof(numbuf), ",tabId:%lld,statusCode:%d,fromCache:false",
             (long long)tid, code);
    pb_sbuf_append(&js, numbuf);
    pb_sbuf_append(&js, "}]);");
    pb_ext_task *ui_t = pb_ext_make_task(4, -1, 0, uuids[i], js.data);
    pb_sbuf_free(&js);
    if (ui_t)
      cef_post_task(TID_UI, &ui_t->base);
  }
}

// ---- Content Script & CSS Injector + Lifecycle Events ----------------------

static void pb_ext_inject_css_in_frame(cef_frame_t *frame, const char *uuid,
                                       const char *css_code) {
  if (!frame || !css_code || css_code[0] == '\0')
    return;
  pb_sbuf js;
  pb_sbuf_init(&js, strlen(css_code) + 256);
  pb_sbuf_append(&js, "(function(){var s=document.createElement('style');"
                      "s.setAttribute('data-pb-ext',");
  pb_sbuf_append_json_str(&js, uuid ? uuid : "");
  pb_sbuf_append(&js, ");s.textContent=");
  pb_sbuf_append_json_str(&js, css_code);
  pb_sbuf_append(&js, ";(document.head||document.documentElement).appendChild(s);})();");
  cef_string_t cs = {0}, us = {0};
  set_cef_string(&cs, js.data);
  set_cef_string(&us, "moz-extension://css-inject");
  frame->execute_java_script(frame, &cs, &us, 0);
  cef_string_clear(&cs);
  cef_string_clear(&us);
  pb_sbuf_free(&js);
}

static void pb_ext_inject_for_frame(cef_frame_t *frame, int is_start) {
  if (!frame)
    return;
  cef_string_userfree_t u = frame->get_url(frame);
  char url[2048] = "";
  copy_cef_string_to_buf(u, url, sizeof(url));
  if (u)
    cef_string_userfree_free(u);
  if (url[0] == '\0' || strncmp(url, "moz-extension://", 16) == 0 ||
      strncmp(url, "about:", 6) == 0)
    return;
  int is_main = frame->is_main(frame);

  // Snapshot matching extensions (heap-allocated to avoid stack overflow when
  // PB_EXT_MAX_DNR_RULES is 4096 — Critique #84).
  pb_ext_manifest *list =
      (pb_ext_manifest *)calloc(PB_EXT_MAX_LOADED, sizeof(pb_ext_manifest));
  if (!list)
    return;
  char tokens[PB_EXT_MAX_LOADED][33];
  int has_dyn[PB_EXT_MAX_LOADED];
  int count = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    if (g_ext_reg.items[i].enabled &&
        (g_ext_reg.items[i].manifest.content_script_count > 0 ||
         g_ext_reg.items[i].dyn_cs_count > 0)) {
      list[count] = g_ext_reg.items[i].manifest;
      snprintf(tokens[count], 33, "%s", g_ext_reg.items[i].cs_token);
      has_dyn[count] = g_ext_reg.items[i].dyn_cs_count > 0 ? 1 : 0;
      count++;
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);

  for (int i = 0; i < count; ++i) {
    const pb_ext_manifest *m = &list[i];
    char *mtxt = NULL;
    char *ltxt = NULL;
    for (int c = 0; c < m->content_script_count; ++c) {
      const pb_ext_content_script *cs = &m->content_scripts[c];
      int want = is_start ? (cs->run_at == 2) : (cs->run_at != 2);
      if (!want)
        continue;
      if (!is_main && !cs->all_frames)
        continue;
      if (!pb_ext_cs_matches_url(cs, url))
        continue;

      // Inject CSS files first.
      for (int k = 0; k < cs->css_count; ++k) {
        char fpath[PATH_MAX + 280];
        const char *rel = cs->css[k];
        snprintf(fpath, sizeof(fpath), "%s/%s", m->dir,
                 rel[0] == '/' ? (rel + 1) : rel);
        char *css = pb_ext_read_file_text(fpath, NULL);
        if (css) {
          pb_ext_inject_css_in_frame(frame, m->uuid, css);
          free(css);
        }
      }

      // Inject JS files wrapped in capability-scoped Firefox browser/chrome closure.
      if (cs->js_count > 0 && !mtxt) {
        char mpath[PATH_MAX + 32];
        snprintf(mpath, sizeof(mpath), "%s/manifest.json", m->dir);
        mtxt = pb_ext_read_file_text(mpath, NULL);
        ltxt = pb_ext_load_locales_text(m->dir, m->default_locale);
      }
      for (int k = 0; k < cs->js_count; ++k) {
        char fpath[PATH_MAX + 280];
        const char *rel = cs->js[k];
        snprintf(fpath, sizeof(fpath), "%s/%s", m->dir,
                 rel[0] == '/' ? (rel + 1) : rel);
        char *body = pb_ext_read_file_text(fpath, NULL);
        if (!body)
          continue;
        size_t wlen = 0;
        char *wrapped = pb_ext_build_content_script_js(
            m->uuid, m->gecko_id, tokens[i], mtxt, ltxt, body, &wlen);
        free(body);
        if (wrapped) {
          char src_url[320];
          snprintf(src_url, sizeof(src_url), "moz-extension://%s/%s", m->uuid,
                   rel[0] == '/' ? (rel + 1) : rel);
          cef_string_t code_s = {0}, url_s = {0};
          set_cef_string(&code_s, wrapped);
          set_cef_string(&url_s, src_url);
          frame->execute_java_script(frame, &code_s, &url_s, 0);
          cef_string_clear(&code_s);
          cef_string_clear(&url_s);
          free(wrapped);
        }
      }
    }
    // Execute dynamic content scripts (browser.contentScripts.register /
    // browser.scripting.registerContentScripts).
    if (has_dyn[i]) {
      pb_ext_dyn_cs *dyn_copy =
          (pb_ext_dyn_cs *)calloc(PB_EXT_MAX_DYN_CS, sizeof(pb_ext_dyn_cs));
      int dyn_n = 0;
      if (dyn_copy) {
        pthread_mutex_lock(&g_ext_reg.mu);
        int ridx = pb_ext_reg_find_locked(m->uuid);
        if (ridx >= 0) {
          const pb_ext_record *rec = &g_ext_reg.items[ridx];
          for (int d = 0; d < rec->dyn_cs_count && dyn_n < PB_EXT_MAX_DYN_CS; ++d) {
            const pb_ext_dyn_cs *dc = &rec->dyn_cs[d];
            int want = is_start ? (dc->run_at == 2) : (dc->run_at != 2);
            if (!want || (!is_main && !dc->all_frames) ||
                !pb_ext_dyn_cs_matches_url(dc, url))
              continue;
            dyn_copy[dyn_n] = *dc;
            dyn_copy[dyn_n].js_code = dc->js_code ? strdup(dc->js_code) : NULL;
            dyn_copy[dyn_n].css_code = dc->css_code ? strdup(dc->css_code) : NULL;
            dyn_n++;
          }
        }
        pthread_mutex_unlock(&g_ext_reg.mu);
      }

      for (int d = 0; d < dyn_n; ++d) {
        pb_ext_dyn_cs *dc = &dyn_copy[d];
        for (int k = 0; k < dc->css_file_count; ++k) {
          char fpath[PATH_MAX + 280];
          const char *rel = dc->css_files[k];
          snprintf(fpath, sizeof(fpath), "%s/%s", m->dir,
                   rel[0] == '/' ? (rel + 1) : rel);
          char *css = pb_ext_read_file_text(fpath, NULL);
          if (css) {
            pb_ext_inject_css_in_frame(frame, m->uuid, css);
            free(css);
          }
        }
        if (dc->css_code && dc->css_code[0])
          pb_ext_inject_css_in_frame(frame, m->uuid, dc->css_code);

        if ((dc->js_file_count > 0 || (dc->js_code && dc->js_code[0])) && !mtxt) {
          char mpath[PATH_MAX + 32];
          snprintf(mpath, sizeof(mpath), "%s/manifest.json", m->dir);
          mtxt = pb_ext_read_file_text(mpath, NULL);
          ltxt = pb_ext_load_locales_text(m->dir, m->default_locale);
        }
        for (int k = 0; k < dc->js_file_count; ++k) {
          char fpath[PATH_MAX + 280];
          const char *rel = dc->js_files[k];
          snprintf(fpath, sizeof(fpath), "%s/%s", m->dir,
                   rel[0] == '/' ? (rel + 1) : rel);
          char *body = pb_ext_read_file_text(fpath, NULL);
          if (!body)
            continue;
          size_t wlen = 0;
          char *wrapped = pb_ext_build_content_script_js(
              m->uuid, m->gecko_id, tokens[i], mtxt, ltxt, body, &wlen);
          free(body);
          if (wrapped) {
            cef_string_t cs = {0}, us = {0};
            set_cef_string(&cs, wrapped);
            set_cef_string(&us, "moz-extension://dyn-cs");
            frame->execute_java_script(frame, &cs, &us, 0);
            cef_string_clear(&cs);
            cef_string_clear(&us);
            free(wrapped);
          }
        }
        if (dc->js_code && dc->js_code[0]) {
          size_t wlen = 0;
          char *wrapped = pb_ext_build_content_script_js(
              m->uuid, m->gecko_id, tokens[i], mtxt, ltxt, dc->js_code, &wlen);
          if (wrapped) {
            cef_string_t cs = {0}, us = {0};
            set_cef_string(&cs, wrapped);
            set_cef_string(&us, "moz-extension://dyn-cs-inline");
            frame->execute_java_script(frame, &cs, &us, 0);
            cef_string_clear(&cs);
            cef_string_clear(&us);
            free(wrapped);
          }
        }
        free(dc->js_code);
        free(dc->css_code);
      }
      free(dyn_copy);
    }
    free(mtxt);
    free(ltxt);
  }
  free(list);
}

static void pb_ext_notify_tab_load(pb_engine_tab *tab, const char *url,
                                   int complete) {
  if (!tab || !url || strncmp(url, "moz-extension://", 16) == 0)
    return;
  uint64_t app_id = 1;
  pthread_mutex_lock(&g_live_tabs_mu);
  for (int i = 0; i < g_live_tab_count; ++i) {
    if (g_live_tabs[i] == tab && g_live_tab_ids[i] > 0) {
      app_id = g_live_tab_ids[i];
      break;
    }
  }
  pthread_mutex_unlock(&g_live_tabs_mu);

  char uuids[PB_EXT_MAX_LOADED][64];
  int n = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  for (int i = 0; i < g_ext_reg.count; ++i) {
    if (g_ext_reg.items[i].enabled && g_ext_reg.items[i].bg_running)
      snprintf(uuids[n++], 64, "%s", g_ext_reg.items[i].manifest.uuid);
  }
  pthread_mutex_unlock(&g_ext_reg.mu);

  for (int i = 0; i < n; ++i) {
    cef_browser_t *bg = pb_ext_acquire_bg_browser(uuids[i]);
    if (!bg)
      continue;
    pb_sbuf js;
    pb_sbuf_init(&js, 512);
    char idstr[32];
    snprintf(idstr, sizeof(idstr), "%llu", (unsigned long long)app_id);
    pb_sbuf_append(&js, "if(window.__pbExtDispatch){window.__pbExtDispatch(");
    pb_sbuf_append_json_str(&js, uuids[i]);
    pb_sbuf_append(&js, ",'tabs.onUpdated',[");
    pb_sbuf_append(&js, idstr);
    pb_sbuf_append(&js, ",{status:");
    pb_sbuf_append_json_str(&js, complete ? "complete" : "loading");
    pb_sbuf_append(&js, ",url:");
    pb_sbuf_append_json_str(&js, url);
    pb_sbuf_append(&js, "},{id:");
    pb_sbuf_append(&js, idstr);
    pb_sbuf_append(&js, ",url:");
    pb_sbuf_append_json_str(&js, url);
    pb_sbuf_append(&js, ",status:");
    pb_sbuf_append_json_str(&js, complete ? "complete" : "loading");
    pb_sbuf_append(&js, "}]);window.__pbExtDispatch(");
    pb_sbuf_append_json_str(&js, uuids[i]);
    pb_sbuf_append(&js, complete ? ",'webNavigation.onCompleted',[{tabId:"
                                 : ",'webNavigation.onCommitted',[{tabId:");
    pb_sbuf_append(&js, idstr);
    pb_sbuf_append(&js, ",frameId:0,url:");
    pb_sbuf_append_json_str(&js, url);
    pb_sbuf_append(&js, "}]);}");
    pb_ext_exec_js_on_browser(bg, js.data, "moz-extension://nav-event");
    pb_sbuf_free(&js);
    bg->base.release(&bg->base);
  }
}

// ---- Cross-context Message Reply Table & IPC Dispatcher --------------------

#define PB_EXT_MAX_MSG_REPLIES 32
typedef struct pb_ext_msg_reply {
  int in_use;
  uint64_t reply_id;
  char req_id[96];
  cef_browser_t *caller_browser;
} pb_ext_msg_reply;

static pb_ext_msg_reply g_msg_replies[PB_EXT_MAX_MSG_REPLIES];
static uint64_t g_msg_reply_next = 1;

// ---- Bidirectional Long-Lived Port Router (runtime.connect / tabs.connect) --

#define PB_EXT_MAX_PORTS 64
typedef struct pb_ext_port_entry {
  int in_use;
  char port_id[96];
  char ext_uuid[64];
  char name[128];
  int client_is_cs;
  cef_browser_t *client_browser;
  cef_browser_t *peer_browser;
} pb_ext_port_entry;

static pb_ext_port_entry g_ext_ports[PB_EXT_MAX_PORTS];

static void pb_ext_port_dispatch_js(cef_browser_t *target, int is_cs,
                                    const char *uuid, const char *kind,
                                    const char *port_id, const char *name,
                                    const char *gecko_id, const char *sender_url,
                                    const pb_json *msg_val) {
  if (!target)
    return;
  pb_sbuf js;
  pb_sbuf_init(&js, 256);
  if (is_cs) {
    pb_sbuf_append(&js, "if(window.__pbCsPortEvents&&window.__pbCsPortEvents[");
    pb_sbuf_append_json_str(&js, uuid);
    pb_sbuf_append(&js, "])window.__pbCsPortEvents[");
    pb_sbuf_append_json_str(&js, uuid);
    pb_sbuf_append(&js, "](");
  } else {
    pb_sbuf_append(&js, "if(window.__pbExtPortEvent)window.__pbExtPortEvent(");
    pb_sbuf_append_json_str(&js, uuid);
    pb_sbuf_append(&js, ",");
  }
  pb_sbuf_append_json_str(&js, kind);
  pb_sbuf_append(&js, ",");
  pb_sbuf_append_json_str(&js, port_id);
  pb_sbuf_append(&js, ",");
  pb_sbuf_append_json_str(&js, name ? name : "");
  pb_sbuf_append(&js, ",{id:");
  pb_sbuf_append_json_str(&js, gecko_id ? gecko_id : "");
  if (sender_url && sender_url[0]) {
    pb_sbuf_append(&js, ",url:");
    pb_sbuf_append_json_str(&js, sender_url);
  }
  pb_sbuf_append(&js, "},");
  if (msg_val)
    pb_sbuf_append_json_val(&js, msg_val);
  else
    pb_sbuf_append(&js, "null");
  pb_sbuf_append(&js, ");");
  pb_ext_exec_js_on_browser(target, js.data, "moz-extension://port-event");
  pb_sbuf_free(&js);
}

// ---- Container-Aware browser.cookies.* <-> CefCookieManager Bridge ---------

static cef_cookie_manager_t *
pb_ext_acquire_cookie_manager(const char *store_id) {
  cef_request_context_t *ctx = NULL;
  if (store_id && strcmp(store_id, "firefox-container-1") == 0)
    ctx = acquire_container_context("personal");
  else if (store_id && strcmp(store_id, "firefox-container-2") == 0)
    ctx = acquire_container_context("work");
  else if (store_id && strcmp(store_id, "firefox-container-3") == 0)
    ctx = acquire_container_context("banking");
  else if (store_id && strcmp(store_id, "firefox-container-4") == 0)
    ctx = acquire_container_context("shopping");
  else
    ctx = cef_request_context_get_global_context();
  if (!ctx)
    return NULL;
  cef_cookie_manager_t *cm = ctx->get_cookie_manager(ctx, NULL);
  ctx->base.base.release(&ctx->base.base);
  return cm;
}

static void pb_ext_append_cookie_json(pb_sbuf *sb, const cef_cookie_t *c,
                                      const char *store_id) {
  char name[256] = "", val[1024] = "", dom[256] = "", path[512] = "";
  copy_cef_string_to_buf(&c->name, name, sizeof(name));
  copy_cef_string_to_buf(&c->value, val, sizeof(val));
  copy_cef_string_to_buf(&c->domain, dom, sizeof(dom));
  copy_cef_string_to_buf(&c->path, path, sizeof(path));
  const char *ss = "no_restriction";
  if (c->same_site == CEF_COOKIE_SAME_SITE_LAX_MODE) ss = "lax";
  else if (c->same_site == CEF_COOKIE_SAME_SITE_STRICT_MODE) ss = "strict";
  else if (c->same_site == CEF_COOKIE_SAME_SITE_UNSPECIFIED) ss = "unspecified";

  pb_sbuf_append(sb, "{\"name\":");
  pb_sbuf_append_json_str(sb, name);
  pb_sbuf_append(sb, ",\"value\":");
  pb_sbuf_append_json_str(sb, val);
  pb_sbuf_append(sb, ",\"domain\":");
  pb_sbuf_append_json_str(sb, dom);
  pb_sbuf_append(sb, ",\"hostOnly\":");
  pb_sbuf_append(sb, (dom[0] != '.') ? "true" : "false");
  pb_sbuf_append(sb, ",\"path\":");
  pb_sbuf_append_json_str(sb, path[0] ? path : "/");
  pb_sbuf_append(sb, ",\"secure\":");
  pb_sbuf_append(sb, c->secure ? "true" : "false");
  pb_sbuf_append(sb, ",\"httpOnly\":");
  pb_sbuf_append(sb, c->httponly ? "true" : "false");
  pb_sbuf_append(sb, ",\"sameSite\":");
  pb_sbuf_append_json_str(sb, ss);
  pb_sbuf_append(sb, ",\"session\":");
  pb_sbuf_append(sb, c->has_expires ? "false" : "true");
  if (c->has_expires) {
    double exp_s = (double)(c->expires.val / 1000000LL - 11644473600LL);
    char eb[64];
    snprintf(eb, sizeof(eb), ",\"expirationDate\":%.0f", exp_s);
    pb_sbuf_append(sb, eb);
  }
  pb_sbuf_append(sb, ",\"storeId\":");
  pb_sbuf_append_json_str(sb, (store_id && store_id[0]) ? store_id
                                                        : "firefox-default");
  pb_sbuf_append(sb, ",\"firstPartyDomain\":\"\"}");
}

static void pb_ext_send_ipc_reply(cef_frame_t *frame, const char *req_id,
                                  int ok, const char *result_json);

typedef struct pb_ext_cookie_visitor {
  cef_cookie_visitor_t base;
  atomic_int ref_count;
  cef_browser_t *reply_browser;
  char req_id[96];
  char store_id[64];
  char filter_name[256];
  char filter_domain[256];
  int single;
  int matched;
  int replied;
  pb_sbuf sb;
} pb_ext_cookie_visitor;

static void pb_ext_cv_finish(pb_ext_cookie_visitor *v) {
  if (v->replied)
    return;
  v->replied = 1;
  if (!v->single)
    pb_sbuf_append(&v->sb, "]");
  if (v->reply_browser) {
    cef_frame_t *f = v->reply_browser->get_main_frame(v->reply_browser);
    if (f) {
      const char *payload =
          v->single ? (v->matched ? v->sb.data : "null") : v->sb.data;
      pb_ext_send_ipc_reply(f, v->req_id, 1, payload);
      f->base.release(&f->base);
    }
    v->reply_browser->base.release(&v->reply_browser->base);
    v->reply_browser = NULL;
  }
}

static void CEF_CALLBACK cv_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_cookie_visitor *)s)->ref_count, 1);
}
static int CEF_CALLBACK cv_release(cef_base_ref_counted_t *s) {
  pb_ext_cookie_visitor *v = (pb_ext_cookie_visitor *)s;
  if (atomic_fetch_sub(&v->ref_count, 1) == 1) {
    pb_ext_cv_finish(v);
    pb_sbuf_free(&v->sb);
    free(v);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK cv_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_cookie_visitor *)s)->ref_count) == 1;
}
static int CEF_CALLBACK cv_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_cookie_visitor *)s)->ref_count) > 0;
}
static int CEF_CALLBACK cv_visit(cef_cookie_visitor_t *s,
                                 const cef_cookie_t *cookie, int count,
                                 int total, int *deleteCookie) {
  pb_ext_cookie_visitor *v = (pb_ext_cookie_visitor *)s;
  if (deleteCookie)
    *deleteCookie = 0;
  if (cookie && !v->replied) {
    char cname[256] = "", cdom[256] = "";
    copy_cef_string_to_buf(&cookie->name, cname, sizeof(cname));
    copy_cef_string_to_buf(&cookie->domain, cdom, sizeof(cdom));
    int ok = 1;
    if (v->filter_name[0] && strcmp(cname, v->filter_name) != 0)
      ok = 0;
    if (ok && v->filter_domain[0] && strstr(cdom, v->filter_domain) == NULL)
      ok = 0;
    if (ok) {
      if (v->single) {
        pb_ext_append_cookie_json(&v->sb, cookie, v->store_id);
        v->matched = 1;
        pb_ext_cv_finish(v);
        return 0;
      } else {
        if (v->matched > 0)
          pb_sbuf_append(&v->sb, ",");
        pb_ext_append_cookie_json(&v->sb, cookie, v->store_id);
        v->matched++;
      }
    }
  }
  if (count + 1 >= total)
    pb_ext_cv_finish(v);
  return 1;
}

typedef struct pb_ext_set_cookie_cb {
  cef_set_cookie_callback_t base;
  atomic_int ref_count;
  cef_browser_t *reply_browser;
  char req_id[96];
  char *cookie_json;
} pb_ext_set_cookie_cb;

static void CEF_CALLBACK scc_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_set_cookie_cb *)s)->ref_count, 1);
}
static int CEF_CALLBACK scc_release(cef_base_ref_counted_t *s) {
  pb_ext_set_cookie_cb *cb = (pb_ext_set_cookie_cb *)s;
  if (atomic_fetch_sub(&cb->ref_count, 1) == 1) {
    if (cb->reply_browser)
      cb->reply_browser->base.release(&cb->reply_browser->base);
    free(cb->cookie_json);
    free(cb);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK scc_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_set_cookie_cb *)s)->ref_count) == 1;
}
static int CEF_CALLBACK scc_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_set_cookie_cb *)s)->ref_count) > 0;
}
static void CEF_CALLBACK scc_on_complete(cef_set_cookie_callback_t *s,
                                         int success) {
  pb_ext_set_cookie_cb *cb = (pb_ext_set_cookie_cb *)s;
  if (cb->reply_browser) {
    cef_frame_t *f = cb->reply_browser->get_main_frame(cb->reply_browser);
    if (f) {
      pb_ext_send_ipc_reply(f, cb->req_id, 1,
                            (success && cb->cookie_json) ? cb->cookie_json
                                                         : "null");
      f->base.release(&f->base);
    }
    cb->reply_browser->base.release(&cb->reply_browser->base);
    cb->reply_browser = NULL;
  }
}

typedef struct pb_ext_del_cookie_cb {
  cef_delete_cookies_callback_t base;
  atomic_int ref_count;
  cef_browser_t *reply_browser;
  char req_id[96];
  char *reply_json;
} pb_ext_del_cookie_cb;

static void CEF_CALLBACK dcc_add_ref(cef_base_ref_counted_t *s) {
  atomic_fetch_add(&((pb_ext_del_cookie_cb *)s)->ref_count, 1);
}
static int CEF_CALLBACK dcc_release(cef_base_ref_counted_t *s) {
  pb_ext_del_cookie_cb *cb = (pb_ext_del_cookie_cb *)s;
  if (atomic_fetch_sub(&cb->ref_count, 1) == 1) {
    if (cb->reply_browser)
      cb->reply_browser->base.release(&cb->reply_browser->base);
    free(cb->reply_json);
    free(cb);
    return 1;
  }
  return 0;
}
static int CEF_CALLBACK dcc_has_one(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_del_cookie_cb *)s)->ref_count) == 1;
}
static int CEF_CALLBACK dcc_has_any(cef_base_ref_counted_t *s) {
  return atomic_load(&((pb_ext_del_cookie_cb *)s)->ref_count) > 0;
}
static void CEF_CALLBACK dcc_on_complete(cef_delete_cookies_callback_t *s,
                                         int num_deleted) {
  pb_ext_del_cookie_cb *cb = (pb_ext_del_cookie_cb *)s;
  if (cb->reply_browser) {
    cef_frame_t *f = cb->reply_browser->get_main_frame(cb->reply_browser);
    if (f) {
      pb_ext_send_ipc_reply(
          f, cb->req_id, 1,
          (num_deleted > 0 && cb->reply_json) ? cb->reply_json : "null");
      f->base.release(&f->base);
    }
    cb->reply_browser->base.release(&cb->reply_browser->base);
    cb->reply_browser = NULL;
  }
}

static void pb_ext_send_ipc_reply(cef_frame_t *frame, const char *req_id,
                                  int ok, const char *result_json) {
  if (!frame || !req_id)
    return;
  const char *res = (result_json && result_json[0]) ? result_json : "null";
  pb_sbuf js;
  pb_sbuf_init(&js, strlen(res) + 192);
  if (strncmp(req_id, "cs:", 3) == 0) {
    // Format: "cs:<uuid>:<num>"
    const char *c1 = req_id + 3;
    const char *c2 = strchr(c1, ':');
    if (c2) {
      char uuid[64] = "";
      size_t ul = (size_t)(c2 - c1);
      if (ul < sizeof(uuid)) {
        memcpy(uuid, c1, ul);
        uuid[ul] = '\0';
      }
      pb_sbuf_append(&js, "if(window.__pbCsResolvers&&window.__pbCsResolvers[");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, "])window.__pbCsResolvers[");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, "](");
      pb_sbuf_append_json_str(&js, c2 + 1);
      pb_sbuf_append(&js, ok ? ",true," : ",false,");
      pb_sbuf_append(&js, res);
      pb_sbuf_append(&js, ");");
    }
  } else {
    pb_sbuf_append(&js, "if(window.__pbExtResolve)window.__pbExtResolve(");
    pb_sbuf_append_json_str(&js, req_id);
    pb_sbuf_append(&js, ok ? ",true," : ",false,");
    pb_sbuf_append(&js, res);
    pb_sbuf_append(&js, ");");
  }
  if (js.len > 0) {
    cef_string_t cs = {0}, us = {0};
    set_cef_string(&cs, js.data);
    set_cef_string(&us, "moz-extension://ipc-reply");
    frame->execute_java_script(frame, &cs, &us, 0);
    cef_string_clear(&cs);
    cef_string_clear(&us);
  }
  pb_sbuf_free(&js);
}

static int pb_ext_handle_ipc(cef_browser_t *browser, cef_frame_t *frame,
                             cef_process_message_t *message) {
  if (!browser || !frame || !message)
    return 0;
  cef_string_userfree_t mname = message->get_name(message);
  char name_buf[64] = "";
  copy_cef_string_to_buf(mname, name_buf, sizeof(name_buf));
  if (mname)
    cef_string_userfree_free(mname);
  if (strcmp(name_buf, "pb_ext_ipc") != 0)
    return 0;

  cef_list_value_t *list = message->get_argument_list(message);
  if (!list || list->get_size(list) < 5) {
    if (list)
      list->base.release(&list->base);
    return 1;
  }
  char req_id[96] = "", uuid[64] = "", token[64] = "", method[96] = "";
  cef_string_userfree_t s0 = list->get_string(list, 0);
  cef_string_userfree_t s1 = list->get_string(list, 1);
  cef_string_userfree_t s2 = list->get_string(list, 2);
  cef_string_userfree_t s3 = list->get_string(list, 3);
  cef_string_userfree_t s4 = list->get_string(list, 4);
  copy_cef_string_to_buf(s0, req_id, sizeof(req_id));
  copy_cef_string_to_buf(s1, uuid, sizeof(uuid));
  copy_cef_string_to_buf(s2, token, sizeof(token));
  copy_cef_string_to_buf(s3, method, sizeof(method));
  char *args_raw = NULL;
  if (s4 && s4->str && s4->length > 0) {
    cef_string_utf8_t u8 = {0};
    if (cef_string_to_utf8(s4->str, s4->length, &u8) && u8.str) {
      args_raw = (char *)malloc(u8.length + 1);
      if (args_raw) {
        memcpy(args_raw, u8.str, u8.length);
        args_raw[u8.length] = '\0';
      }
    }
    cef_string_utf8_clear(&u8);
  }
  if (s0) cef_string_userfree_free(s0);
  if (s1) cef_string_userfree_free(s1);
  if (s2) cef_string_userfree_free(s2);
  if (s3) cef_string_userfree_free(s3);
  if (s4) cef_string_userfree_free(s4);
  list->base.release(&list->base);

  // Verify sender origin & capability token!
  cef_string_userfree_t fu = frame->get_url(frame);
  char frame_url[512] = "";
  copy_cef_string_to_buf(fu, frame_url, sizeof(frame_url));
  if (fu)
    cef_string_userfree_free(fu);

  char expected_prefix[96];
  snprintf(expected_prefix, sizeof(expected_prefix), "moz-extension://%s/",
           uuid);
  int is_privileged =
      (strncmp(frame_url, expected_prefix, strlen(expected_prefix)) == 0);

  char ext_dir[PATH_MAX] = "";
  char ext_gecko_id[192] = "";
  char ext_token[33] = "";
  int found = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0 && g_ext_reg.items[idx].enabled) {
    snprintf(ext_dir, sizeof(ext_dir), "%s", g_ext_reg.items[idx].manifest.dir);
    snprintf(ext_gecko_id, sizeof(ext_gecko_id), "%s",
             g_ext_reg.items[idx].manifest.gecko_id);
    snprintf(ext_token, sizeof(ext_token), "%s", g_ext_reg.items[idx].cs_token);
    found = 1;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);

  if (!found || strcmp(token, ext_token) != 0) {
    free(args_raw);
    pb_ext_send_ipc_reply(frame, req_id, 0, "\"Unauthorized extension IPC\"");
    return 1;
  }

  // Non-moz-extension frames (content scripts) may ONLY call safe APIs.
  if (!is_privileged &&
      strcmp(method, "storage.get") != 0 &&
      strcmp(method, "storage.set") != 0 &&
      strcmp(method, "storage.remove") != 0 &&
      strcmp(method, "storage.clear") != 0 &&
      strcmp(method, "runtime.sendMessage") != 0 &&
      strcmp(method, "runtime.reply") != 0 &&
      strcmp(method, "port.connect") != 0 &&
      strcmp(method, "port.post") != 0 &&
      strcmp(method, "port.disconnect") != 0) {
    free(args_raw);
    pb_ext_send_ipc_reply(frame, req_id, 0, "\"Privileged API denied in content script\"");
    return 1;
  }

  pb_json *args = args_raw ? pb_json_parse(args_raw, strlen(args_raw)) : NULL;
  free(args_raw);

  // ---- storage.* -----------------------------------------------------------
  if (strcmp(method, "storage.get") == 0) {
    const char *area = pb_json_str(pb_json_get(args, "area"));
    char *json = pb_ext_storage_get_area_json(ext_dir, area);
    pb_ext_send_ipc_reply(frame, req_id, 1, json ? json : "{}");
    free(json);
  } else if (strcmp(method, "storage.set") == 0) {
    const char *area = pb_json_str(pb_json_get(args, "area"));
    const pb_json *items = pb_json_get(args, "items");
    pb_ext_storage_set_items(ext_dir, area, items);
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    // Broadcast storage.onChanged to background host.
    cef_browser_t *bg = pb_ext_acquire_bg_browser(uuid);
    if (bg && items && items->type == PB_J_OBJ) {
      pb_sbuf js;
      pb_sbuf_init(&js, 256);
      pb_sbuf_append(&js, "if(window.__pbExtDispatch)window.__pbExtDispatch(");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, ",'storage.onChanged',[{");
      for (size_t i = 0; i < items->kv_count; ++i) {
        if (i > 0) pb_sbuf_append(&js, ",");
        pb_sbuf_append_json_str(&js, items->kvs[i].key);
        pb_sbuf_append(&js, ":{newValue:");
        pb_sbuf_append_json_val(&js, items->kvs[i].val);
        pb_sbuf_append(&js, "}");
      }
      pb_sbuf_append(&js, "},");
      pb_sbuf_append_json_str(&js, (area && strcmp(area, "sync") == 0) ? "sync" : "local");
      pb_sbuf_append(&js, "]);");
      pb_ext_exec_js_on_browser(bg, js.data, "moz-extension://storage-event");
      pb_sbuf_free(&js);
      bg->base.release(&bg->base);
    }
  } else if (strcmp(method, "storage.remove") == 0) {
    const char *area = pb_json_str(pb_json_get(args, "area"));
    pb_ext_storage_remove_keys(ext_dir, area, pb_json_get(args, "keys"));
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "storage.clear") == 0) {
    const char *area = pb_json_str(pb_json_get(args, "area"));
    pb_ext_storage_clear(ext_dir, area);
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- runtime.sendMessage / runtime.reply ---------------------------------
  } else if (strcmp(method, "runtime.sendMessage") == 0) {
    cef_browser_t *bg = pb_ext_acquire_bg_browser(uuid);
    if (bg) {
      int rslot = -1;
      for (int i = 0; i < PB_EXT_MAX_MSG_REPLIES; ++i) {
        if (!g_msg_replies[i].in_use) {
          rslot = i;
          break;
        }
      }
      char rid_s[32] = "";
      if (rslot >= 0) {
        g_msg_replies[rslot].in_use = 1;
        g_msg_replies[rslot].reply_id = g_msg_reply_next++;
        snprintf(g_msg_replies[rslot].req_id,
                 sizeof(g_msg_replies[rslot].req_id), "%s", req_id);
        browser->base.add_ref(&browser->base);
        g_msg_replies[rslot].caller_browser = browser;
        snprintf(rid_s, sizeof(rid_s), "%llu",
                 (unsigned long long)g_msg_replies[rslot].reply_id);
      }
      pb_sbuf js;
      pb_sbuf_init(&js, 256);
      pb_sbuf_append(&js, "if(window.__pbExtHandleMessage)window.__pbExtHandleMessage(");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_str(&js, rid_s);
      pb_sbuf_append(&js, ",");
      pb_sbuf_append_json_val(&js, pb_json_get(args, "message"));
      pb_sbuf_append(&js, ",{id:");
      pb_sbuf_append_json_str(&js, ext_gecko_id);
      pb_sbuf_append(&js, ",url:");
      pb_sbuf_append_json_str(&js, frame_url);
      pb_sbuf_append(&js, "});");
      pb_ext_exec_js_on_browser(bg, js.data, "moz-extension://msg");
      pb_sbuf_free(&js);
      bg->base.release(&bg->base);
      if (rslot < 0)
        pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    }
  } else if (strcmp(method, "runtime.reply") == 0) {
    const char *rid = pb_json_str(pb_json_get(args, "replyId"));
    if (rid && rid[0]) {
      uint64_t idv = (uint64_t)strtoull(rid, NULL, 10);
      for (int i = 0; i < PB_EXT_MAX_MSG_REPLIES; ++i) {
        if (g_msg_replies[i].in_use && g_msg_replies[i].reply_id == idv) {
          cef_browser_t *cb = g_msg_replies[i].caller_browser;
          char orig_req[96];
          snprintf(orig_req, sizeof(orig_req), "%s", g_msg_replies[i].req_id);
          g_msg_replies[i].in_use = 0;
          g_msg_replies[i].caller_browser = NULL;
          if (cb) {
            cef_frame_t *cf = cb->get_main_frame(cb);
            if (cf) {
              pb_sbuf rj;
              pb_sbuf_init(&rj, 128);
              pb_sbuf_append_json_val(&rj, pb_json_get(args, "response"));
              pb_ext_send_ipc_reply(cf, orig_req, 1, rj.data);
              pb_sbuf_free(&rj);
              cf->base.release(&cf->base);
            }
            cb->base.release(&cb->base);
          }
          break;
        }
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- tabs.query / tabs.get / tabs.getCurrent -----------------------------
  } else if (strcmp(method, "tabs.query") == 0 ||
             strcmp(method, "tabs.get") == 0 ||
             strcmp(method, "tabs.getCurrent") == 0) {
    char *tjson = NULL;
    pthread_mutex_lock(&g_ext_reg.mu);
    if (g_ext_reg.tabs_json) {
      size_t n = strlen(g_ext_reg.tabs_json);
      tjson = (char *)malloc(n + 1);
      if (tjson)
        memcpy(tjson, g_ext_reg.tabs_json, n + 1);
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_json *tarr = tjson ? pb_json_parse(tjson, strlen(tjson)) : NULL;
    free(tjson);

    if (strcmp(method, "tabs.query") == 0) {
      const pb_json *q_act = pb_json_get(args, "active");
      const pb_json *q_pin = pb_json_get(args, "pinned");
      const char *q_url = pb_json_str(pb_json_get(args, "url"));
      pb_sbuf out;
      pb_sbuf_init(&out, 256);
      pb_sbuf_append(&out, "[");
      int first = 1;
      if (tarr && tarr->type == PB_J_ARR) {
        for (size_t i = 0; i < tarr->item_count; ++i) {
          const pb_json *t = tarr->items[i];
          if (q_act && q_act->type == PB_J_BOOL) {
            const pb_json *ta = pb_json_get(t, "active");
            if (!ta || ta->bval != q_act->bval)
              continue;
          }
          if (q_pin && q_pin->type == PB_J_BOOL) {
            const pb_json *tp = pb_json_get(t, "pinned");
            if (!tp || tp->bval != q_pin->bval)
              continue;
          }
          if (q_url && q_url[0]) {
            const char *tu = pb_json_str(pb_json_get(t, "url"));
            if (!tu || !pb_ext_match_pattern(q_url, tu))
              continue;
          }
          if (!first) pb_sbuf_append(&out, ",");
          first = 0;
          pb_sbuf_append_json_val(&out, t);
        }
      }
      pb_sbuf_append(&out, "]");
      pb_ext_send_ipc_reply(frame, req_id, 1, out.data);
      pb_sbuf_free(&out);
    } else {
      const pb_json *qid = pb_json_get(args, "tabId");
      int64_t want_id = (qid && qid->type == PB_J_NUM) ? (int64_t)qid->nval : -1;
      pb_sbuf out;
      pb_sbuf_init(&out, 128);
      int matched = 0;
      if (tarr && tarr->type == PB_J_ARR) {
        for (size_t i = 0; i < tarr->item_count; ++i) {
          const pb_json *t = tarr->items[i];
          const pb_json *tid = pb_json_get(t, "id");
          const pb_json *ta = pb_json_get(t, "active");
          if ((want_id > 0 && tid && (int64_t)tid->nval == want_id) ||
              (want_id <= 0 && ta && ta->bval)) {
            pb_sbuf_append_json_val(&out, t);
            matched = 1;
            break;
          }
        }
      }
      pb_ext_send_ipc_reply(frame, req_id, 1, matched ? out.data : "null");
      pb_sbuf_free(&out);
    }
    pb_json_free(tarr);

  // ---- tabs.sendMessage / executeScript / insertCSS / removeCSS ------------
  } else if (strcmp(method, "tabs.sendMessage") == 0) {
    const pb_json *tid = pb_json_get(args, "tabId");
    int64_t target_id = (tid && tid->type == PB_J_NUM) ? (int64_t)tid->nval : -1;
    cef_browser_t *tb = pb_ext_acquire_tab_browser(target_id);
    if (tb) {
      int rslot = -1;
      for (int i = 0; i < PB_EXT_MAX_MSG_REPLIES; ++i) {
        if (!g_msg_replies[i].in_use) { rslot = i; break; }
      }
      char rid_s[32] = "";
      if (rslot >= 0) {
        g_msg_replies[rslot].in_use = 1;
        g_msg_replies[rslot].reply_id = g_msg_reply_next++;
        snprintf(g_msg_replies[rslot].req_id,
                 sizeof(g_msg_replies[rslot].req_id), "%s", req_id);
        browser->base.add_ref(&browser->base);
        g_msg_replies[rslot].caller_browser = browser;
        snprintf(rid_s, sizeof(rid_s), "%llu",
                 (unsigned long long)g_msg_replies[rslot].reply_id);
      }
      pb_sbuf js;
      pb_sbuf_init(&js, 256);
      pb_sbuf_append(&js, "if(window.__pbCsDispatchers&&window.__pbCsDispatchers[");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, "])window.__pbCsDispatchers[");
      pb_sbuf_append_json_str(&js, uuid);
      pb_sbuf_append(&js, "]('runtime.onMessage',");
      pb_sbuf_append_json_val(&js, pb_json_get(args, "message"));
      pb_sbuf_append(&js, ",{id:");
      pb_sbuf_append_json_str(&js, ext_gecko_id);
      pb_sbuf_append(&js, "},");
      pb_sbuf_append_json_str(&js, rid_s);
      pb_sbuf_append(&js, ");");
      pb_ext_exec_js_on_browser(tb, js.data, "moz-extension://tab-msg");
      pb_sbuf_free(&js);
      tb->base.release(&tb->base);
      if (rslot < 0)
        pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    }
  } else if (strcmp(method, "tabs.executeScript") == 0 ||
             strcmp(method, "tabs.insertCSS") == 0 ||
             strcmp(method, "tabs.removeCSS") == 0) {
    const pb_json *tid = pb_json_get(args, "tabId");
    int64_t target_id = (tid && tid->type == PB_J_NUM) ? (int64_t)tid->nval : -1;
    cef_browser_t *tb = pb_ext_acquire_tab_browser(target_id);
    if (tb) {
      cef_frame_t *tf = tb->get_main_frame(tb);
      if (tf) {
        const char *code = pb_json_str(pb_json_get(args, "code"));
        const char *file = pb_json_str(pb_json_get(args, "file"));
        char *file_txt = NULL;
        if ((!code || code[0] == '\0') && file && file[0] != '\0' &&
            pb_zip_is_safe_relpath(file[0] == '/' ? (file + 1) : file)) {
          char fpath[PATH_MAX + 280];
          snprintf(fpath, sizeof(fpath), "%s/%s", ext_dir,
                   file[0] == '/' ? (file + 1) : file);
          file_txt = pb_ext_read_file_text(fpath, NULL);
          code = file_txt;
        }
        if (strcmp(method, "tabs.removeCSS") == 0) {
          pb_sbuf js;
          pb_sbuf_init(&js, 192);
          pb_sbuf_append(&js, "document.querySelectorAll('style[data-pb-ext=");
          pb_sbuf_append_json_str(&js, uuid);
          pb_sbuf_append(&js, "]').forEach(function(e){e.remove();});");
          pb_ext_exec_js_on_browser(tb, js.data, "moz-extension://remove-css");
          pb_sbuf_free(&js);
        } else if (strcmp(method, "tabs.insertCSS") == 0 && code && code[0]) {
          pb_ext_inject_css_in_frame(tf, uuid, code);
        } else if (code && code[0]) {
          char mpath[PATH_MAX + 32];
          snprintf(mpath, sizeof(mpath), "%s/manifest.json", ext_dir);
          char *mtxt = pb_ext_read_file_text(mpath, NULL);
          char *ltxt = pb_ext_load_locales_text(ext_dir, NULL);
          size_t wlen = 0;
          char *wrapped = pb_ext_build_content_script_js(
              uuid, ext_gecko_id, ext_token, mtxt, ltxt, code, &wlen);
          free(mtxt);
          free(ltxt);
          if (wrapped) {
            pb_ext_exec_js_on_browser(tb, wrapped, "moz-extension://exec-script");
            free(wrapped);
          }
        }
        free(file_txt);
        tf->base.release(&tf->base);
      }
      tb->base.release(&tb->base);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "[null]");

  // ---- browserAction / action ----------------------------------------------
  } else if (strncmp(method, "action.", 7) == 0) {
    char reply[320] = "null";
    pthread_mutex_lock(&g_ext_reg.mu);
    int ridx = pb_ext_reg_find_locked(uuid);
    if (ridx >= 0) {
      pb_ext_record *r = &g_ext_reg.items[ridx];
      if (strcmp(method, "action.setBadgeText") == 0) {
        const char *txt = pb_json_str(pb_json_get(args, "text"));
        snprintf(r->badge_text, sizeof(r->badge_text), "%s", txt ? txt : "");
      } else if (strcmp(method, "action.getBadgeText") == 0) {
        snprintf(reply, sizeof(reply), "\"%s\"", r->badge_text);
      } else if (strcmp(method, "action.setBadgeBackgroundColor") == 0) {
        const char *col = pb_json_str(pb_json_get(args, "color"));
        if (col && col[0])
          snprintf(r->badge_color, sizeof(r->badge_color), "%s", col);
      } else if (strcmp(method, "action.setTitle") == 0) {
        const char *t = pb_json_str(pb_json_get(args, "title"));
        snprintf(r->action_title_override, sizeof(r->action_title_override),
                 "%s", t ? t : "");
      } else if (strcmp(method, "action.getTitle") == 0) {
        snprintf(reply, sizeof(reply), "\"%s\"",
                 r->action_title_override[0] ? r->action_title_override
                                             : r->manifest.action_title);
      } else if (strcmp(method, "action.setPopup") == 0) {
        const char *p = pb_json_str(pb_json_get(args, "popup"));
        snprintf(r->action_popup_override, sizeof(r->action_popup_override),
                 "%s", p ? p : "");
      } else if (strcmp(method, "action.getPopup") == 0) {
        snprintf(reply, sizeof(reply), "\"%s\"",
                 r->action_popup_override[0] ? r->action_popup_override
                                             : r->manifest.action_popup);
      } else if (strcmp(method, "action.setIcon") == 0) {
        const char *ip = pb_json_str(pb_json_get(args, "path"));
        if (ip && ip[0]) {
          snprintf(r->action_icon_override, sizeof(r->action_icon_override),
                   "%s", ip);
          pb_ext_record_load_icon_locked(r, ip);
        }
      } else if (strcmp(method, "action.openPopup") == 0) {
        pb_sbuf act;
        pb_sbuf_init(&act, 128);
        pb_sbuf_append(&act, "{\"op\":\"open_popup\",\"uuid\":");
        pb_sbuf_append_json_str(&act, uuid);
        pb_sbuf_append(&act, "}");
        pb_ext_reg_push_ui_action_locked(act.data);
        pb_sbuf_free(&act);
      }
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_ext_send_ipc_reply(frame, req_id, 1, reply);

  // ---- webRequest.register & webRequest.resolve ----------------------------
  } else if (strcmp(method, "webRequest.register") == 0) {
    const char *ev = pb_json_str(pb_json_get(args, "event"));
    const pb_json *blk = pb_json_get(args, "blocking");
    const pb_json *urls = pb_json_get(args, "urls");
    const pb_json *types = pb_json_get(args, "types");
    if (ev && ev[0]) {
      pthread_mutex_lock(&g_ext_reg.mu);
      int ridx = pb_ext_reg_find_locked(uuid);
      if (ridx >= 0 && g_ext_reg.items[ridx].wr_hook_count < PB_EXT_MAX_WR_HOOKS) {
        pb_ext_wr_hook *h =
            &g_ext_reg.items[ridx].wr_hooks[g_ext_reg.items[ridx].wr_hook_count++];
        memset(h, 0, sizeof(*h));
        snprintf(h->event_name, sizeof(h->event_name), "%s", ev);
        h->blocking = (blk && blk->type == PB_J_BOOL && blk->bval) ? 1 : 0;
        if (urls && urls->type == PB_J_ARR) {
          for (size_t i = 0; i < urls->item_count && h->pattern_count < PB_EXT_MAX_WR_PATTERNS; ++i) {
            const char *p = pb_json_str(urls->items[i]);
            if (p && p[0])
              snprintf(h->patterns[h->pattern_count++], 256, "%s", p);
          }
        }
        if (types && types->type == PB_J_ARR) {
          for (size_t i = 0; i < types->item_count && h->type_count < 12; ++i) {
            const char *tp = pb_json_str(types->items[i]);
            if (tp && tp[0])
              snprintf(h->types[h->type_count++], 32, "%s", tp);
          }
        }
      }
      pthread_mutex_unlock(&g_ext_reg.mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "webRequest.resolve") == 0) {
    const char *wr_id_str = pb_json_str(pb_json_get(args, "reqId"));
    const pb_json *dec = pb_json_get(args, "decision");
    if (wr_id_str) {
      int slot_idx = -1;
      unsigned long long rid = 0;
      if (sscanf(wr_id_str, "%d:%llu", &slot_idx, &rid) == 2) {
        pb_sbuf dj;
        pb_sbuf_init(&dj, 128);
        pb_sbuf_append_json_val(&dj, dec);
        pb_ext_task *io_t =
            pb_ext_make_task(2, slot_idx, (uint64_t)rid, uuid, dj.data);
        pb_sbuf_free(&dj);
        if (io_t)
          cef_post_task(TID_IO, &io_t->base);
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- webRequest.filterResponseData (StreamFilter IPC) --------------------
  } else if (strcmp(method, "webRequest.attachFilter") == 0) {
    const char *wr_id_str = pb_json_str(pb_json_get(args, "reqId"));
    if (wr_id_str && wr_id_str[0]) {
      int slot_idx = -1;
      unsigned long long rid = 0;
      uint64_t cid = 0;
      if (sscanf(wr_id_str, "%d:%llu", &slot_idx, &rid) == 2 &&
          slot_idx >= 0 && slot_idx < PB_EXT_MAX_PENDING_WR &&
          g_wr_slots[slot_idx].id == (uint64_t)rid) {
        cid = g_wr_slots[slot_idx].cef_req_id;
      }
      if (cid != 0) {
        pthread_mutex_lock(&g_sf_mu);
        pb_ext_sf_ensure_init_locked();
        for (int i = 0; i < PB_EXT_MAX_STREAM_FILTERS; ++i) {
          if (!g_sf_slots[i].in_use) {
            g_sf_slots[i].in_use = 1;
            g_sf_slots[i].cef_req_id = cid;
            snprintf(g_sf_slots[i].wr_req_id, sizeof(g_sf_slots[i].wr_req_id),
                     "%s", wr_id_str);
            snprintf(g_sf_slots[i].ext_uuid, sizeof(g_sf_slots[i].ext_uuid),
                     "%s", uuid);
            g_sf_slots[i].done = 0;
            g_sf_slots[i].disconnect = 0;
            free(g_sf_slots[i].out_data);
            g_sf_slots[i].out_data = NULL;
            g_sf_slots[i].out_len = 0;
            break;
          }
        }
        pthread_mutex_unlock(&g_sf_mu);
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "webRequest.filterClose") == 0) {
    const char *wr_id_str = pb_json_str(pb_json_get(args, "reqId"));
    const char *mode = pb_json_str(pb_json_get(args, "mode"));
    const char *b64 = pb_json_str(pb_json_get(args, "dataB64"));
    if (wr_id_str && wr_id_str[0]) {
      pthread_mutex_lock(&g_sf_mu);
      for (int i = 0; i < PB_EXT_MAX_STREAM_FILTERS; ++i) {
        if (g_sf_slots[i].in_use &&
            strcmp(g_sf_slots[i].wr_req_id, wr_id_str) == 0 &&
            strcmp(g_sf_slots[i].ext_uuid, uuid) == 0) {
          if (mode && strcmp(mode, "disconnect") == 0) {
            g_sf_slots[i].disconnect = 1;
          } else {
            free(g_sf_slots[i].out_data);
            g_sf_slots[i].out_data = NULL;
            g_sf_slots[i].out_len = 0;
            if (b64 && b64[0]) {
              size_t dlen = 0;
              g_sf_slots[i].out_data = pb_base64_decode(b64, strlen(b64), &dlen);
              g_sf_slots[i].out_len = dlen;
            } else {
              g_sf_slots[i].out_data = (uint8_t *)calloc(1, 1);
              g_sf_slots[i].out_len = 0;
            }
          }
          g_sf_slots[i].done = 1;
          pthread_cond_signal(&g_sf_slots[i].cond);
          break;
        }
      }
      pthread_mutex_unlock(&g_sf_mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- Bidirectional Port Messaging (port.connect / port.post / disconnect) -
  } else if (strcmp(method, "port.connect") == 0) {
    const char *pid = pb_json_str(pb_json_get(args, "portId"));
    const char *pname = pb_json_str(pb_json_get(args, "name"));
    const char *target = pb_json_str(pb_json_get(args, "target"));
    const pb_json *jtid = pb_json_get(args, "tabId");
    if (pid && pid[0]) {
      cef_browser_t *peer = NULL;
      int peer_is_cs = 0;
      if (target && strcmp(target, "tab") == 0 && jtid && jtid->type == PB_J_NUM) {
        peer = pb_ext_acquire_tab_browser((int64_t)jtid->nval);
        peer_is_cs = 1;
      } else {
        peer = pb_ext_acquire_bg_browser(uuid);
      }
      if (peer) {
        int slot = -1;
        for (int i = 0; i < PB_EXT_MAX_PORTS; ++i) {
          if (!g_ext_ports[i].in_use) { slot = i; break; }
        }
        if (slot >= 0) {
          pb_ext_port_entry *pe = &g_ext_ports[slot];
          memset(pe, 0, sizeof(*pe));
          pe->in_use = 1;
          snprintf(pe->port_id, sizeof(pe->port_id), "%s", pid);
          snprintf(pe->ext_uuid, sizeof(pe->ext_uuid), "%s", uuid);
          snprintf(pe->name, sizeof(pe->name), "%s", pname ? pname : "");
          pe->client_is_cs = is_privileged ? 0 : 1;
          browser->base.add_ref(&browser->base);
          pe->client_browser = browser;
          pe->peer_browser = peer;
          pb_ext_port_dispatch_js(peer, peer_is_cs, uuid, "connect", pid,
                                  pe->name, ext_gecko_id, frame_url, NULL);
        } else {
          peer->base.release(&peer->base);
        }
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "port.post") == 0) {
    const char *pid = pb_json_str(pb_json_get(args, "portId"));
    const pb_json *msgv = pb_json_get(args, "message");
    if (pid && pid[0]) {
      int sender_id = browser->get_identifier(browser);
      for (int i = 0; i < PB_EXT_MAX_PORTS; ++i) {
        pb_ext_port_entry *pe = &g_ext_ports[i];
        if (!pe->in_use || strcmp(pe->port_id, pid) != 0 ||
            strcmp(pe->ext_uuid, uuid) != 0)
          continue;
        int c_id = pe->client_browser ? pe->client_browser->get_identifier(pe->client_browser) : -1;
        if (sender_id == c_id && pe->peer_browser) {
          int peer_is_cs = (strncmp(pe->port_id, "pt_", 3) == 0) ? 1 : 0;
          pb_ext_port_dispatch_js(pe->peer_browser, peer_is_cs, uuid, "message",
                                  pid, pe->name, ext_gecko_id, frame_url, msgv);
        } else if (pe->client_browser) {
          pb_ext_port_dispatch_js(pe->client_browser, pe->client_is_cs, uuid,
                                  "message", pid, pe->name, ext_gecko_id,
                                  frame_url, msgv);
        }
        break;
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "port.disconnect") == 0) {
    const char *pid = pb_json_str(pb_json_get(args, "portId"));
    if (pid && pid[0]) {
      int sender_id = browser->get_identifier(browser);
      for (int i = 0; i < PB_EXT_MAX_PORTS; ++i) {
        pb_ext_port_entry *pe = &g_ext_ports[i];
        if (!pe->in_use || strcmp(pe->port_id, pid) != 0 ||
            strcmp(pe->ext_uuid, uuid) != 0)
          continue;
        int c_id = pe->client_browser ? pe->client_browser->get_identifier(pe->client_browser) : -1;
        if (sender_id == c_id && pe->peer_browser) {
          int peer_is_cs = (strncmp(pe->port_id, "pt_", 3) == 0) ? 1 : 0;
          pb_ext_port_dispatch_js(pe->peer_browser, peer_is_cs, uuid,
                                  "disconnect", pid, pe->name, ext_gecko_id,
                                  NULL, NULL);
        } else if (pe->client_browser) {
          pb_ext_port_dispatch_js(pe->client_browser, pe->client_is_cs, uuid,
                                  "disconnect", pid, pe->name, ext_gecko_id,
                                  NULL, NULL);
        }
        if (pe->client_browser)
          pe->client_browser->base.release(&pe->client_browser->base);
        if (pe->peer_browser)
          pe->peer_browser->base.release(&pe->peer_browser->base);
        memset(pe, 0, sizeof(*pe));
        break;
      }
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- Dynamic Content Scripts (browser.contentScripts / browser.scripting) -
  } else if (strcmp(method, "cs.register") == 0) {
    const pb_json *arr = pb_json_get(args, "scripts");
    if (arr && arr->type == PB_J_ARR) {
      pthread_mutex_lock(&g_ext_reg.mu);
      int ridx = pb_ext_reg_find_locked(uuid);
      if (ridx >= 0) {
        pb_ext_record *r = &g_ext_reg.items[ridx];
        for (size_t i = 0; i < arr->item_count && r->dyn_cs_count < PB_EXT_MAX_DYN_CS; ++i) {
          const pb_json *sc = arr->items[i];
          if (!sc || sc->type != PB_J_OBJ)
            continue;
          const char *id = pb_json_str(pb_json_get(sc, "id"));
          pb_ext_dyn_cs *dc = NULL;
          if (id && id[0]) {
            for (int k = 0; k < r->dyn_cs_count; ++k) {
              if (strcmp(r->dyn_cs[k].id, id) == 0) { dc = &r->dyn_cs[k]; break; }
            }
          }
          if (!dc) {
            dc = &r->dyn_cs[r->dyn_cs_count++];
            memset(dc, 0, sizeof(*dc));
          } else {
            free(dc->js_code); free(dc->css_code);
            memset(dc, 0, sizeof(*dc));
          }
          snprintf(dc->id, sizeof(dc->id), "%s", (id && id[0]) ? id : "dyn");
          const pb_json *ma = pb_json_get(sc, "matches");
          if (ma && ma->type == PB_J_ARR) {
            for (size_t k = 0; k < ma->item_count && dc->match_count < 8; ++k) {
              const char *s = pb_json_str(ma->items[k]);
              if (s && s[0]) snprintf(dc->matches[dc->match_count++], 256, "%s", s);
            }
          }
          const pb_json *ea = pb_json_get(sc, "excludeMatches");
          if (ea && ea->type == PB_J_ARR) {
            for (size_t k = 0; k < ea->item_count && dc->exclude_count < 4; ++k) {
              const char *s = pb_json_str(ea->items[k]);
              if (s && s[0]) snprintf(dc->exclude_matches[dc->exclude_count++], 256, "%s", s);
            }
          }
          const pb_json *ja = pb_json_get(sc, "js");
          if (ja && ja->type == PB_J_ARR) {
            for (size_t k = 0; k < ja->item_count && dc->js_file_count < 4; ++k) {
              const char *s = pb_json_str(ja->items[k]);
              if (s && s[0]) snprintf(dc->js_files[dc->js_file_count++], 256, "%s", s);
            }
          }
          const pb_json *ca = pb_json_get(sc, "css");
          if (ca && ca->type == PB_J_ARR) {
            for (size_t k = 0; k < ca->item_count && dc->css_file_count < 4; ++k) {
              const char *s = pb_json_str(ca->items[k]);
              if (s && s[0]) snprintf(dc->css_files[dc->css_file_count++], 256, "%s", s);
            }
          }
          const char *jcode = pb_json_str(pb_json_get(sc, "jsCode"));
          if (jcode && jcode[0]) dc->js_code = strdup(jcode);
          const char *ccode = pb_json_str(pb_json_get(sc, "cssCode"));
          if (ccode && ccode[0]) dc->css_code = strdup(ccode);
          const char *ra = pb_json_str(pb_json_get(sc, "runAt"));
          if (ra && strcmp(ra, "document_start") == 0) dc->run_at = 2;
          else if (ra && strcmp(ra, "document_end") == 0) dc->run_at = 1;
          else dc->run_at = 0;
          const pb_json *af = pb_json_get(sc, "allFrames");
          dc->all_frames = (af && af->type == PB_J_BOOL && af->bval) ? 1 : 0;
        }
      }
      pthread_mutex_unlock(&g_ext_reg.mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "cs.unregister") == 0) {
    const pb_json *ids = pb_json_get(args, "ids");
    pthread_mutex_lock(&g_ext_reg.mu);
    int ridx = pb_ext_reg_find_locked(uuid);
    if (ridx >= 0) {
      pb_ext_record *r = &g_ext_reg.items[ridx];
      if (!ids || ids->type != PB_J_ARR || ids->item_count == 0) {
        pb_ext_record_free_dyn_locked(r);
      } else {
        for (size_t i = 0; i < ids->item_count; ++i) {
          const char *id = pb_json_str(ids->items[i]);
          if (!id) continue;
          for (int k = 0; k < r->dyn_cs_count;) {
            if (strcmp(r->dyn_cs[k].id, id) == 0) {
              free(r->dyn_cs[k].js_code);
              free(r->dyn_cs[k].css_code);
              r->dyn_cs[k] = r->dyn_cs[--r->dyn_cs_count];
            } else {
              ++k;
            }
          }
        }
      }
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "cs.list") == 0) {
    pb_sbuf out;
    pb_sbuf_init(&out, 256);
    pb_sbuf_append(&out, "[");
    pthread_mutex_lock(&g_ext_reg.mu);
    int ridx = pb_ext_reg_find_locked(uuid);
    if (ridx >= 0) {
      const pb_ext_record *r = &g_ext_reg.items[ridx];
      for (int i = 0; i < r->dyn_cs_count; ++i) {
        if (i > 0) pb_sbuf_append(&out, ",");
        pb_sbuf_append(&out, "{\"id\":");
        pb_sbuf_append_json_str(&out, r->dyn_cs[i].id);
        pb_sbuf_append(&out, ",\"matches\":[");
        for (int k = 0; k < r->dyn_cs[i].match_count; ++k) {
          if (k > 0) pb_sbuf_append(&out, ",");
          pb_sbuf_append_json_str(&out, r->dyn_cs[i].matches[k]);
        }
        pb_sbuf_append(&out, "]}");
      }
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_sbuf_append(&out, "]");
    pb_ext_send_ipc_reply(frame, req_id, 1, out.data);
    pb_sbuf_free(&out);

  // ---- Firefox menus / contextMenus CRUD -----------------------------------
  } else if (strcmp(method, "menus.create") == 0) {
    const char *mid = pb_json_str(pb_json_get(args, "id"));
    const char *title = pb_json_str(pb_json_get(args, "title"));
    const pb_json *ctxs = pb_json_get(args, "contexts");
    const pb_json *en = pb_json_get(args, "enabled");
    const pb_json *vis = pb_json_get(args, "visible");
    if (mid && mid[0] && title && title[0]) {
      pthread_mutex_lock(&g_ext_reg.mu);
      int ridx = pb_ext_reg_find_locked(uuid);
      if (ridx >= 0) {
        pb_ext_record *r = &g_ext_reg.items[ridx];
        pb_ext_menu_record *mr = NULL;
        for (int i = 0; i < r->menu_count; ++i) {
          if (strcmp(r->menus[i].id, mid) == 0) { mr = &r->menus[i]; break; }
        }
        if (!mr && r->menu_count < PB_EXT_MAX_MENUS)
          mr = &r->menus[r->menu_count++];
        if (mr) {
          memset(mr, 0, sizeof(*mr));
          snprintf(mr->id, sizeof(mr->id), "%s", mid);
          snprintf(mr->title, sizeof(mr->title), "%s", title);
          mr->enabled = (en && en->type == PB_J_BOOL) ? en->bval : 1;
          mr->visible = (vis && vis->type == PB_J_BOOL) ? vis->bval : 1;
          if (ctxs && ctxs->type == PB_J_ARR && ctxs->item_count > 0) {
            size_t pos = 0;
            for (size_t i = 0; i < ctxs->item_count; ++i) {
              const char *c = pb_json_str(ctxs->items[i]);
              if (c && c[0]) {
                int w = snprintf(mr->contexts + pos, sizeof(mr->contexts) - pos,
                                 "%s%s", pos ? "," : "", c);
                if (w > 0 && pos + (size_t)w < sizeof(mr->contexts))
                  pos += (size_t)w;
              }
            }
          } else {
            snprintf(mr->contexts, sizeof(mr->contexts), "page");
          }
        }
      }
      pthread_mutex_unlock(&g_ext_reg.mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "menus.update") == 0) {
    const char *mid = pb_json_str(pb_json_get(args, "id"));
    const pb_json *props = pb_json_get(args, "props");
    if (mid && props && props->type == PB_J_OBJ) {
      pthread_mutex_lock(&g_ext_reg.mu);
      int ridx = pb_ext_reg_find_locked(uuid);
      if (ridx >= 0) {
        pb_ext_record *r = &g_ext_reg.items[ridx];
        for (int i = 0; i < r->menu_count; ++i) {
          if (strcmp(r->menus[i].id, mid) == 0) {
            const char *t = pb_json_str(pb_json_get(props, "title"));
            if (t) snprintf(r->menus[i].title, sizeof(r->menus[i].title), "%s", t);
            const pb_json *en = pb_json_get(props, "enabled");
            if (en && en->type == PB_J_BOOL) r->menus[i].enabled = en->bval;
            const pb_json *vis = pb_json_get(props, "visible");
            if (vis && vis->type == PB_J_BOOL) r->menus[i].visible = vis->bval;
            break;
          }
        }
      }
      pthread_mutex_unlock(&g_ext_reg.mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "menus.remove") == 0) {
    const char *mid = pb_json_str(pb_json_get(args, "id"));
    if (mid) {
      pthread_mutex_lock(&g_ext_reg.mu);
      int ridx = pb_ext_reg_find_locked(uuid);
      if (ridx >= 0) {
        pb_ext_record *r = &g_ext_reg.items[ridx];
        for (int i = 0; i < r->menu_count; ++i) {
          if (strcmp(r->menus[i].id, mid) == 0) {
            for (int k = i; k + 1 < r->menu_count; ++k)
              r->menus[k] = r->menus[k + 1];
            r->menu_count--;
            break;
          }
        }
      }
      pthread_mutex_unlock(&g_ext_reg.mu);
    }
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "menus.removeAll") == 0) {
    pthread_mutex_lock(&g_ext_reg.mu);
    int ridx = pb_ext_reg_find_locked(uuid);
    if (ridx >= 0)
      g_ext_reg.items[ridx].menu_count = 0;
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");

  // ---- Container-Aware browser.cookies.* -----------------------------------
  } else if (strcmp(method, "cookies.get") == 0 ||
             strcmp(method, "cookies.getAll") == 0) {
    const char *store_id = pb_json_str(pb_json_get(args, "storeId"));
    const char *curl = pb_json_str(pb_json_get(args, "url"));
    const char *cname = pb_json_str(pb_json_get(args, "name"));
    const char *cdom = pb_json_str(pb_json_get(args, "domain"));
    int single = (strcmp(method, "cookies.get") == 0);
    cef_cookie_manager_t *cm = pb_ext_acquire_cookie_manager(store_id);
    if (cm) {
      pb_ext_cookie_visitor *v =
          (pb_ext_cookie_visitor *)calloc(1, sizeof(pb_ext_cookie_visitor));
      if (v) {
        atomic_init(&v->ref_count, 1);
        v->base.base.size = sizeof(cef_cookie_visitor_t);
        v->base.base.add_ref = cv_add_ref;
        v->base.base.release = cv_release;
        v->base.base.has_one_ref = cv_has_one;
        v->base.base.has_at_least_one_ref = cv_has_any;
        v->base.visit = cv_visit;
        browser->base.add_ref(&browser->base);
        v->reply_browser = browser;
        snprintf(v->req_id, sizeof(v->req_id), "%s", req_id);
        snprintf(v->store_id, sizeof(v->store_id), "%s",
                 (store_id && store_id[0]) ? store_id : "firefox-default");
        if (cname) snprintf(v->filter_name, sizeof(v->filter_name), "%s", cname);
        if (cdom) snprintf(v->filter_domain, sizeof(v->filter_domain), "%s", cdom);
        v->single = single;
        pb_sbuf_init(&v->sb, 256);
        if (!single)
          pb_sbuf_append(&v->sb, "[");
        int started = 0;
        if (curl && curl[0]) {
          cef_string_t us = {0};
          set_cef_string(&us, curl);
          started = cm->visit_url_cookies(cm, &us, 1, &v->base);
          cef_string_clear(&us);
        } else {
          started = cm->visit_all_cookies(cm, &v->base);
        }
        if (!started) {
          pb_ext_cv_finish(v);
          v->base.base.release(&v->base.base);
        }
      } else {
        pb_ext_send_ipc_reply(frame, req_id, 1, single ? "null" : "[]");
      }
      cm->base.release(&cm->base);
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, single ? "null" : "[]");
    }
  } else if (strcmp(method, "cookies.set") == 0) {
    const char *store_id = pb_json_str(pb_json_get(args, "storeId"));
    const char *curl = pb_json_str(pb_json_get(args, "url"));
    const char *cname = pb_json_str(pb_json_get(args, "name"));
    const char *cval = pb_json_str(pb_json_get(args, "value"));
    const char *cdom = pb_json_str(pb_json_get(args, "domain"));
    const char *cpath = pb_json_str(pb_json_get(args, "path"));
    const pb_json *csec = pb_json_get(args, "secure");
    const pb_json *chttp = pb_json_get(args, "httpOnly");
    const pb_json *cexp = pb_json_get(args, "expirationDate");
    const char *css = pb_json_str(pb_json_get(args, "sameSite"));
    cef_cookie_manager_t *cm =
        (curl && curl[0] && cname && cname[0])
            ? pb_ext_acquire_cookie_manager(store_id)
            : NULL;
    if (cm) {
      cef_cookie_t ck;
      memset(&ck, 0, sizeof(ck));
      ck.size = sizeof(cef_cookie_t);
      set_cef_string(&ck.name, cname);
      set_cef_string(&ck.value, cval ? cval : "");
      if (cdom && cdom[0]) set_cef_string(&ck.domain, cdom);
      set_cef_string(&ck.path, (cpath && cpath[0]) ? cpath : "/");
      ck.secure = (csec && csec->type == PB_J_BOOL && csec->bval) ? 1 : 0;
      ck.httponly = (chttp && chttp->type == PB_J_BOOL && chttp->bval) ? 1 : 0;
      if (cexp && cexp->type == PB_J_NUM) {
        ck.has_expires = 1;
        ck.expires.val = ((int64_t)cexp->nval + 11644473600LL) * 1000000LL;
      }
      if (css && strcmp(css, "strict") == 0)
        ck.same_site = CEF_COOKIE_SAME_SITE_STRICT_MODE;
      else if (css && strcmp(css, "lax") == 0)
        ck.same_site = CEF_COOKIE_SAME_SITE_LAX_MODE;
      else if (css && strcmp(css, "no_restriction") == 0)
        ck.same_site = CEF_COOKIE_SAME_SITE_NO_RESTRICTION;
      else
        ck.same_site = CEF_COOKIE_SAME_SITE_UNSPECIFIED;

      pb_sbuf cj;
      pb_sbuf_init(&cj, 256);
      pb_ext_append_cookie_json(&cj, &ck, store_id);

      pb_ext_set_cookie_cb *scb =
          (pb_ext_set_cookie_cb *)calloc(1, sizeof(pb_ext_set_cookie_cb));
      if (scb) {
        atomic_init(&scb->ref_count, 1);
        scb->base.base.size = sizeof(cef_set_cookie_callback_t);
        scb->base.base.add_ref = scc_add_ref;
        scb->base.base.release = scc_release;
        scb->base.base.has_one_ref = scc_has_one;
        scb->base.base.has_at_least_one_ref = scc_has_any;
        scb->base.on_complete = scc_on_complete;
        browser->base.add_ref(&browser->base);
        scb->reply_browser = browser;
        snprintf(scb->req_id, sizeof(scb->req_id), "%s", req_id);
        scb->cookie_json = cj.data;
        cef_string_t us = {0};
        set_cef_string(&us, curl);
        if (!cm->set_cookie(cm, &us, &ck, &scb->base)) {
          pb_ext_send_ipc_reply(frame, req_id, 1, "null");
          scb->base.base.release(&scb->base.base);
        }
        cef_string_clear(&us);
      } else {
        pb_sbuf_free(&cj);
        pb_ext_send_ipc_reply(frame, req_id, 1, "null");
      }
      cef_string_clear(&ck.name);
      cef_string_clear(&ck.value);
      cef_string_clear(&ck.domain);
      cef_string_clear(&ck.path);
      cm->base.release(&cm->base);
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    }
  } else if (strcmp(method, "cookies.remove") == 0) {
    const char *store_id = pb_json_str(pb_json_get(args, "storeId"));
    const char *curl = pb_json_str(pb_json_get(args, "url"));
    const char *cname = pb_json_str(pb_json_get(args, "name"));
    cef_cookie_manager_t *cm =
        (curl && curl[0] && cname && cname[0])
            ? pb_ext_acquire_cookie_manager(store_id)
            : NULL;
    if (cm) {
      pb_sbuf rj;
      pb_sbuf_init(&rj, 192);
      pb_sbuf_append(&rj, "{\"url\":");
      pb_sbuf_append_json_str(&rj, curl);
      pb_sbuf_append(&rj, ",\"name\":");
      pb_sbuf_append_json_str(&rj, cname);
      pb_sbuf_append(&rj, ",\"storeId\":");
      pb_sbuf_append_json_str(&rj, (store_id && store_id[0]) ? store_id
                                                             : "firefox-default");
      pb_sbuf_append(&rj, "}");

      pb_ext_del_cookie_cb *dcb =
          (pb_ext_del_cookie_cb *)calloc(1, sizeof(pb_ext_del_cookie_cb));
      if (dcb) {
        atomic_init(&dcb->ref_count, 1);
        dcb->base.base.size = sizeof(cef_delete_cookies_callback_t);
        dcb->base.base.add_ref = dcc_add_ref;
        dcb->base.base.release = dcc_release;
        dcb->base.base.has_one_ref = dcc_has_one;
        dcb->base.base.has_at_least_one_ref = dcc_has_any;
        dcb->base.on_complete = dcc_on_complete;
        browser->base.add_ref(&browser->base);
        dcb->reply_browser = browser;
        snprintf(dcb->req_id, sizeof(dcb->req_id), "%s", req_id);
        dcb->reply_json = rj.data;
        cef_string_t us = {0}, ns = {0};
        set_cef_string(&us, curl);
        set_cef_string(&ns, cname);
        if (!cm->delete_cookies(cm, &us, &ns, &dcb->base)) {
          pb_ext_send_ipc_reply(frame, req_id, 1, "null");
          dcb->base.base.release(&dcb->base.base);
        }
        cef_string_clear(&us);
        cef_string_clear(&ns);
      } else {
        pb_sbuf_free(&rj);
        pb_ext_send_ipc_reply(frame, req_id, 1, "null");
      }
      cm->base.release(&cm->base);
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, "null");
    }

  // ---- declarativeNetRequest.updateDynamicRules ----------------------------
  } else if (strcmp(method, "dnr.updateDynamicRules") == 0) {
    const pb_json *rem = pb_json_get(args, "removeRuleIds");
    const pb_json *add = pb_json_get(args, "addRules");
    pthread_mutex_lock(&g_ext_reg.mu);
    int ridx = pb_ext_reg_find_locked(uuid);
    if (ridx >= 0) {
      pb_ext_manifest *m = &g_ext_reg.items[ridx].manifest;
      if (rem && rem->type == PB_J_ARR) {
        for (size_t i = 0; i < rem->item_count; ++i) {
          int rid = (rem->items[i] && rem->items[i]->type == PB_J_NUM)
                        ? (int)rem->items[i]->nval
                        : -1;
          for (int k = 0; k < m->dnr_rule_count;) {
            if (m->dnr_rules[k].id == rid) {
              m->dnr_rules[k] = m->dnr_rules[--m->dnr_rule_count];
            } else {
              ++k;
            }
          }
        }
      }
      if (add && add->type == PB_J_ARR) {
        for (size_t i = 0; i < add->item_count &&
                           m->dnr_rule_count < PB_EXT_MAX_DNR_RULES;
             ++i) {
          const pb_json *r = add->items[i];
          const pb_json *act = pb_json_get(r, "action");
          const pb_json *cond = pb_json_get(r, "condition");
          const char *atype = pb_json_str(pb_json_get(act, "type"));
          const char *uf = pb_json_str(pb_json_get(cond, "urlFilter"));
          if (!atype || !uf || !uf[0])
            continue;
          pb_ext_dnr_rule rule;
          memset(&rule, 0, sizeof(rule));
          const pb_json *jid = pb_json_get(r, "id");
          rule.id = (jid && jid->type == PB_J_NUM) ? (int)jid->nval : (int)(1000 + i);
          rule.priority = 1;
          if (strcmp(atype, "block") == 0)
            rule.action = PB_DNR_BLOCK;
          else if (strcmp(atype, "redirect") == 0) {
            rule.action = PB_DNR_REDIRECT;
            const char *ru =
                pb_json_str(pb_json_get(pb_json_get(act, "redirect"), "url"));
            if (ru)
              snprintf(rule.redirect_url, sizeof(rule.redirect_url), "%s", ru);
          } else {
            continue;
          }
          if (strncmp(uf, "||", 2) == 0) {
            rule.is_substring_domain = 1;
            snprintf(rule.url_filter, sizeof(rule.url_filter), "%s", uf + 2);
            size_t fl = strlen(rule.url_filter);
            if (fl > 0 && rule.url_filter[fl - 1] == '^')
              rule.url_filter[fl - 1] = '\0';
          } else {
            snprintf(rule.url_filter, sizeof(rule.url_filter), "%s", uf);
          }
          m->dnr_rules[m->dnr_rule_count++] = rule;
        }
      }
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  } else if (strcmp(method, "dnr.getDynamicRules") == 0) {
    pb_ext_send_ipc_reply(frame, req_id, 1, "[]");

  // ---- windows.* / management.* --------------------------------------------
  } else if (strcmp(method, "windows.getCurrent") == 0) {
    pb_ext_send_ipc_reply(
        frame, req_id, 1,
        "{\"id\":1,\"focused\":true,\"top\":0,\"left\":0,\"width\":1280,"
        "\"height\":800,\"incognito\":false,\"type\":\"normal\",\"state\":\"normal\"}");
  } else if (strcmp(method, "windows.getAll") == 0) {
    pb_ext_send_ipc_reply(
        frame, req_id, 1,
        "[{\"id\":1,\"focused\":true,\"incognito\":false,\"type\":\"normal\"}]");
  } else if (strcmp(method, "management.getAll") == 0) {
    pb_sbuf out;
    pb_sbuf_init(&out, 256);
    pb_sbuf_append(&out, "[");
    pthread_mutex_lock(&g_ext_reg.mu);
    for (int i = 0; i < g_ext_reg.count; ++i) {
      const pb_ext_record *r = &g_ext_reg.items[i];
      if (i > 0) pb_sbuf_append(&out, ",");
      pb_sbuf_append(&out, "{\"id\":");
      pb_sbuf_append_json_str(&out, r->manifest.gecko_id);
      pb_sbuf_append(&out, ",\"name\":");
      pb_sbuf_append_json_str(&out, r->manifest.name);
      pb_sbuf_append(&out, ",\"version\":");
      pb_sbuf_append_json_str(&out, r->manifest.version);
      pb_sbuf_append(&out, ",\"enabled\":");
      pb_sbuf_append(&out, r->enabled ? "true" : "false");
      pb_sbuf_append(&out, ",\"type\":\"extension\"}");
    }
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_sbuf_append(&out, "]");
    pb_ext_send_ipc_reply(frame, req_id, 1, out.data);
    pb_sbuf_free(&out);

  // ---- UI-routed actions (tabs.create/update/remove/reload, options, etc.) -
  } else if (strcmp(method, "tabs.create") == 0 ||
             strcmp(method, "tabs.update") == 0 ||
             strcmp(method, "tabs.remove") == 0 ||
             strcmp(method, "tabs.reload") == 0 ||
             strcmp(method, "tabs.goBack") == 0 ||
             strcmp(method, "tabs.goForward") == 0 ||
             strcmp(method, "tabs.duplicate") == 0 ||
             strcmp(method, "runtime.openOptionsPage") == 0 ||
             strcmp(method, "bookmarks.create") == 0 ||
             strcmp(method, "history.deleteAll") == 0 ||
             strcmp(method, "notifications.create") == 0) {
    pb_sbuf act;
    pb_sbuf_init(&act, 256);
    pb_sbuf_append(&act, "{\"op\":");
    pb_sbuf_append_json_str(&act, method);
    pb_sbuf_append(&act, ",\"uuid\":");
    pb_sbuf_append_json_str(&act, uuid);
    pb_sbuf_append(&act, ",\"args\":");
    pb_sbuf_append_json_val(&act, args);
    pb_sbuf_append(&act, "}");
    pthread_mutex_lock(&g_ext_reg.mu);
    pb_ext_reg_push_ui_action_locked(act.data);
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_sbuf_free(&act);
    pb_ext_send_ipc_reply(frame, req_id, 1,
                          strcmp(method, "tabs.create") == 0
                              ? "{\"id\":0,\"windowId\":1,\"active\":true}"
                              : "null");
  } else if (strcmp(method, "bookmarks.getTree") == 0 ||
             strcmp(method, "bookmarks.search") == 0) {
    char *bjson = NULL;
    pthread_mutex_lock(&g_ext_reg.mu);
    if (g_ext_reg.bookmarks_json)
      bjson = strdup(g_ext_reg.bookmarks_json);
    pthread_mutex_unlock(&g_ext_reg.mu);
    if (strcmp(method, "bookmarks.getTree") == 0) {
      pb_sbuf tree;
      pb_sbuf_init(&tree, (bjson ? strlen(bjson) : 4) + 128);
      pb_sbuf_append(&tree,
                     "[{\"id\":\"root________\",\"title\":\"\",\"children\":["
                     "{\"id\":\"toolbar_____\",\"title\":\"Bookmarks Toolbar\",\"children\":");
      pb_sbuf_append(&tree, bjson ? bjson : "[]");
      pb_sbuf_append(&tree, "}]}]");
      pb_ext_send_ipc_reply(frame, req_id, 1, tree.data);
      pb_sbuf_free(&tree);
    } else {
      pb_ext_send_ipc_reply(frame, req_id, 1, bjson ? bjson : "[]");
    }
    free(bjson);
  } else if (strcmp(method, "history.search") == 0) {
    char *hjson = NULL;
    pthread_mutex_lock(&g_ext_reg.mu);
    if (g_ext_reg.history_json)
      hjson = strdup(g_ext_reg.history_json);
    pthread_mutex_unlock(&g_ext_reg.mu);
    pb_ext_send_ipc_reply(frame, req_id, 1, hjson ? hjson : "[]");
    free(hjson);
  } else {
    pb_ext_send_ipc_reply(frame, req_id, 1, "null");
  }

  pb_json_free(args);
  return 1;
}

// ---- Public pb_engine_ext_* C API implementation ---------------------------

int pb_engine_ext_install(const char *source_path, char *out_uuid,
                          size_t uuid_cap, char *out_err, size_t err_cap) {
  char uuid[64] = "";
  if (!pb_ext_reg_install_from_path(source_path, uuid, sizeof(uuid), out_err,
                                    err_cap))
    return 0;
  if (out_uuid && uuid_cap > 0)
    snprintf(out_uuid, uuid_cap, "%s", uuid);
  if (g_initialized)
    pb_ext_start_bg_host_for_uuid(uuid);
  return 1;
}

int pb_engine_ext_set_enabled(const char *uuid, int enabled) {
  if (!uuid || uuid[0] == '\0')
    return 0;
  int changed = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0) {
    g_ext_reg.items[idx].enabled = enabled ? 1 : 0;
    if (!enabled)
      pb_ext_stop_bg_host_locked(&g_ext_reg.items[idx]);
    pb_ext_reg_save_index_locked();
    changed = 1;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (changed && enabled && g_initialized)
    pb_ext_start_bg_host_for_uuid(uuid);
  return changed;
}

int pb_engine_ext_remove(const char *uuid) {
  if (!uuid || uuid[0] == '\0')
    return 0;
  char dir_to_rm[PATH_MAX] = "";
  int removed = 0;
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0) {
    pb_ext_stop_bg_host_locked(&g_ext_reg.items[idx]);
    pb_ext_record_free_dyn_locked(&g_ext_reg.items[idx]);
    free(g_ext_reg.items[idx].icon_rgba);
    g_ext_reg.items[idx].icon_rgba = NULL;
    snprintf(dir_to_rm, sizeof(dir_to_rm), "%s",
             g_ext_reg.items[idx].manifest.dir);
    for (int i = idx; i + 1 < g_ext_reg.count; ++i)
      g_ext_reg.items[i] = g_ext_reg.items[i + 1];
    g_ext_reg.count--;
    pb_ext_reg_save_index_locked();
    removed = 1;
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (removed && dir_to_rm[0] != '\0')
    pb_zip_remove_dir_recursive(dir_to_rm, 0);
  return removed;
}

int pb_engine_ext_list(pb_engine_ext_info *out_items, int max_count) {
  return pb_ext_reg_list(out_items, max_count);
}

int pb_engine_ext_copy_icon_rgba(const char *uuid, uint8_t *dst_rgba,
                                 size_t dst_bytes, int *out_w, int *out_h,
                                 uint64_t *out_rev) {
  return pb_ext_reg_copy_icon_rgba(uuid, dst_rgba, dst_bytes, out_w, out_h,
                                   out_rev);
}

int pb_engine_ext_list_menus(pb_engine_ext_menu_item *out_items,
                             int max_count) {
  return pb_ext_reg_list_menus(out_items, max_count);
}

void pb_engine_ext_click_menu(const char *uuid, const char *menu_id,
                              uint64_t tab_id, const char *page_url,
                              const char *link_url, const char *selection) {
  if (!uuid || !menu_id)
    return;
  cef_browser_t *bg = pb_ext_acquire_bg_browser(uuid);
  if (!bg)
    return;
  pb_sbuf js;
  pb_sbuf_init(&js, 384);
  char idstr[32];
  snprintf(idstr, sizeof(idstr), "%llu",
           (unsigned long long)(tab_id ? tab_id : 1));
  pb_sbuf_append(&js, "if(window.__pbExtDispatch)window.__pbExtDispatch(");
  pb_sbuf_append_json_str(&js, uuid);
  pb_sbuf_append(&js, ",'menus.onClicked',[{menuItemId:");
  pb_sbuf_append_json_str(&js, menu_id);
  pb_sbuf_append(&js, ",pageUrl:");
  pb_sbuf_append_json_str(&js, page_url ? page_url : "");
  if (link_url && link_url[0]) {
    pb_sbuf_append(&js, ",linkUrl:");
    pb_sbuf_append_json_str(&js, link_url);
  }
  if (selection && selection[0]) {
    pb_sbuf_append(&js, ",selectionText:");
    pb_sbuf_append_json_str(&js, selection);
  }
  pb_sbuf_append(&js, ",editable:false},{id:");
  pb_sbuf_append(&js, idstr);
  pb_sbuf_append(&js, ",url:");
  pb_sbuf_append_json_str(&js, page_url ? page_url : "");
  pb_sbuf_append(&js, ",active:true,windowId:1}]);");
  pb_ext_exec_js_on_browser(bg, js.data, "moz-extension://menu-click");
  pb_sbuf_free(&js);
  bg->base.release(&bg->base);
}

void pb_engine_ext_sync_tabs(const char *tabs_json) {
  if (!tabs_json)
    return;
  size_t n = strlen(tabs_json);
  char *cp = (char *)malloc(n + 1);
  if (!cp)
    return;
  memcpy(cp, tabs_json, n + 1);
  pthread_mutex_lock(&g_ext_reg.mu);
  free(g_ext_reg.tabs_json);
  g_ext_reg.tabs_json = cp;
  pthread_mutex_unlock(&g_ext_reg.mu);
}

void pb_engine_ext_sync_bookmarks(const char *bookmarks_json) {
  if (!bookmarks_json)
    return;
  char *cp = strdup(bookmarks_json);
  if (!cp)
    return;
  pthread_mutex_lock(&g_ext_reg.mu);
  free(g_ext_reg.bookmarks_json);
  g_ext_reg.bookmarks_json = cp;
  pthread_mutex_unlock(&g_ext_reg.mu);
}

void pb_engine_ext_sync_history(const char *history_json) {
  if (!history_json)
    return;
  char *cp = strdup(history_json);
  if (!cp)
    return;
  pthread_mutex_lock(&g_ext_reg.mu);
  free(g_ext_reg.history_json);
  g_ext_reg.history_json = cp;
  pthread_mutex_unlock(&g_ext_reg.mu);
}

int pb_engine_ext_poll_action(char *out_json, size_t cap) {
  return pb_ext_reg_pop_ui_action(out_json, cap);
}

void pb_engine_ext_trigger_action(const char *uuid, uint64_t active_tab_id) {
  if (!uuid || uuid[0] == '\0')
    return;
  cef_browser_t *bg = pb_ext_acquire_bg_browser(uuid);
  if (!bg)
    return;
  pb_sbuf js;
  pb_sbuf_init(&js, 192);
  char idstr[32];
  snprintf(idstr, sizeof(idstr), "%llu",
           (unsigned long long)(active_tab_id ? active_tab_id : 1));
  pb_sbuf_append(&js, "if(window.__pbExtDispatch)window.__pbExtDispatch(");
  pb_sbuf_append_json_str(&js, uuid);
  pb_sbuf_append(&js, ",'action.onClicked',[{id:");
  pb_sbuf_append(&js, idstr);
  pb_sbuf_append(&js, ",active:true,windowId:1}]);");
  pb_ext_exec_js_on_browser(bg, js.data, "moz-extension://action-click");
  pb_sbuf_free(&js);
  bg->base.release(&bg->base);
}

int pb_engine_ext_popup_open(const char *uuid, int width, int height) {
  pb_engine_ext_popup_close();
  if (!g_initialized || !uuid || uuid[0] == '\0')
    return 0;
  char popup_url[512] = "";
  pthread_mutex_lock(&g_ext_reg.mu);
  int idx = pb_ext_reg_find_locked(uuid);
  if (idx >= 0 && g_ext_reg.items[idx].enabled) {
    const char *p = g_ext_reg.items[idx].action_popup_override[0]
                        ? g_ext_reg.items[idx].action_popup_override
                        : g_ext_reg.items[idx].manifest.action_popup;
    if (p && p[0] != '\0') {
      snprintf(popup_url, sizeof(popup_url), "moz-extension://%s/%s", uuid,
               p[0] == '/' ? (p + 1) : p);
    }
  }
  pthread_mutex_unlock(&g_ext_reg.mu);
  if (popup_url[0] == '\0')
    return 0;
  g_ext_popup_tab = pb_engine_tab_create(popup_url, width > 100 ? width : 380,
                                         height > 100 ? height : 460, "");
  return g_ext_popup_tab != NULL ? 1 : 0;
}

void pb_engine_ext_popup_close(void) {
  if (g_ext_popup_tab) {
    pb_engine_tab_destroy(g_ext_popup_tab);
    g_ext_popup_tab = NULL;
  }
}

static cef_render_process_handler_t *pb_ext_get_render_process_handler(void) {
  return &g_render_process_handler;
}

static cef_scheme_handler_factory_t *pb_ext_get_scheme_factory(void) {
  return &g_moz_ext_scheme_factory;
}

int pb_engine_ext_popup_poll(int *out_w, int *out_h, uint64_t *out_rev) {
  if (!g_ext_popup_tab)
    return 0;
  pb_engine_tab_state st;
  if (!pb_engine_tab_poll(g_ext_popup_tab, &st))
    return 0;
  if (out_w) *out_w = st.width;
  if (out_h) *out_h = st.height;
  if (out_rev) *out_rev = st.frame_rev;
  return 1;
}

int pb_engine_ext_popup_copy_rgba(uint8_t *dst_rgba, size_t dst_bytes,
                                  int *out_w, int *out_h, uint64_t *out_rev) {
  if (!g_ext_popup_tab)
    return 0;
  return pb_engine_tab_copy_rgba(g_ext_popup_tab, dst_rgba, dst_bytes, out_w,
                                 out_h, out_rev);
}

void pb_engine_ext_popup_mouse_move(int x, int y, int leave) {
  if (g_ext_popup_tab)
    pb_engine_tab_mouse_move(g_ext_popup_tab, x, y, leave);
}
void pb_engine_ext_popup_mouse_button(int x, int y, int button, int mouse_up,
                                      int click_count) {
  if (g_ext_popup_tab)
    pb_engine_tab_mouse_button(g_ext_popup_tab, x, y, button, mouse_up,
                               click_count);
}
void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy) {
  if (g_ext_popup_tab)
    pb_engine_tab_mouse_wheel(g_ext_popup_tab, x, y, dx, dy);
}
void pb_engine_ext_popup_key(int windows_vk, uint32_t mods, int is_down) {
  if (g_ext_popup_tab)
    pb_engine_tab_key(g_ext_popup_tab, windows_vk, mods, is_down);
}
void pb_engine_ext_popup_char(uint32_t codepoint) {
  if (g_ext_popup_tab)
    pb_engine_tab_char(g_ext_popup_tab, codepoint);
}

#endif // PB_EXT_CEF_H
