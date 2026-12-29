// SPDX-License-Identifier: AGPL-3.0-only
// pb_ext_manifest.h: pure-C11 Firefox WebExtension (MV2 + MV3) manifest.json
// parser, _locales i18n resolver, URL match-pattern engine, and native MV3
// declarativeNetRequest static ruleset loader/evaluator.
#ifndef PB_EXT_MANIFEST_H
#define PB_EXT_MANIFEST_H

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PB_EXT_MAX_BG_SCRIPTS 32
#define PB_EXT_MAX_CONTENT_SCRIPTS 64
#define PB_EXT_MAX_CS_ITEMS 32
#define PB_EXT_MAX_PERMS 64
// Critique #84: raise MV3 declarativeNetRequest static rule cap 8x above legacy
// embedded ceilings so full privacy rulesets (uBO / AdGuard / LibRedirect) load
// without artificial Chromium-style rule truncation.
#define PB_EXT_MAX_DNR_RULES 4096
#define PB_EXT_MAX_WAR 64

// ---- Compact Pure-C11 JSON DOM ---------------------------------------------

typedef enum pb_json_type {
  PB_J_NULL = 0,
  PB_J_BOOL,
  PB_J_NUM,
  PB_J_STR,
  PB_J_ARR,
  PB_J_OBJ,
} pb_json_type;

typedef struct pb_json pb_json;

typedef struct pb_json_kv {
  char *key;
  pb_json *val;
} pb_json_kv;

struct pb_json {
  pb_json_type type;
  int bval;
  double nval;
  char *sval;
  pb_json **items;
  size_t item_count;
  pb_json_kv *kvs;
  size_t kv_count;
};

static inline void pb_json_free(pb_json *v) {
  if (!v)
    return;
  free(v->sval);
  if (v->items) {
    for (size_t i = 0; i < v->item_count; ++i)
      pb_json_free(v->items[i]);
    free(v->items);
  }
  if (v->kvs) {
    for (size_t i = 0; i < v->kv_count; ++i) {
      free(v->kvs[i].key);
      pb_json_free(v->kvs[i].val);
    }
    free(v->kvs);
  }
  free(v);
}

typedef struct pb_jcur {
  const char *s;
  size_t len;
  size_t pos;
  int depth;
} pb_jcur;

static inline void pb_j_skip(pb_jcur *c) {
  while (c->pos < c->len) {
    char ch = c->s[c->pos];
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
      c->pos++;
    } else if (ch == '/' && c->pos + 1 < c->len && c->s[c->pos + 1] == '/') {
      // Tolerate // comments found in some Firefox manifests.
      c->pos += 2;
      while (c->pos < c->len && c->s[c->pos] != '\n')
        c->pos++;
    } else if (ch == '/' && c->pos + 1 < c->len && c->s[c->pos + 1] == '*') {
      c->pos += 2;
      while (c->pos + 1 < c->len &&
             !(c->s[c->pos] == '*' && c->s[c->pos + 1] == '/'))
        c->pos++;
      if (c->pos + 1 < c->len)
        c->pos += 2;
    } else {
      break;
    }
  }
}

static inline char *pb_j_parse_string(pb_jcur *c) {
  pb_j_skip(c);
  if (c->pos >= c->len || c->s[c->pos] != '"')
    return NULL;
  c->pos++;
  size_t cap = 64;
  size_t out_n = 0;
  char *out = (char *)malloc(cap);
  if (!out)
    return NULL;
  while (c->pos < c->len) {
    char ch = c->s[c->pos++];
    if (ch == '"') {
      out[out_n] = '\0';
      return out;
    }
    if (out_n + 8 >= cap) {
      cap *= 2;
      char *nb = (char *)realloc(out, cap);
      if (!nb) {
        free(out);
        return NULL;
      }
      out = nb;
    }
    if (ch == '\\' && c->pos < c->len) {
      char e = c->s[c->pos++];
      switch (e) {
      case '"':  out[out_n++] = '"';  break;
      case '\\': out[out_n++] = '\\'; break;
      case '/':  out[out_n++] = '/';  break;
      case 'b':  out[out_n++] = '\b'; break;
      case 'f':  out[out_n++] = '\f'; break;
      case 'n':  out[out_n++] = '\n'; break;
      case 'r':  out[out_n++] = '\r'; break;
      case 't':  out[out_n++] = '\t'; break;
      case 'u': {
        if (c->pos + 4 <= c->len) {
          unsigned cp = 0;
          for (int i = 0; i < 4; ++i) {
            char h = c->s[c->pos++];
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
            else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
          }
          if (cp < 0x80u) {
            out[out_n++] = (char)cp;
          } else if (cp < 0x800u) {
            out[out_n++] = (char)(0xC0u | (cp >> 6));
            out[out_n++] = (char)(0x80u | (cp & 0x3Fu));
          } else {
            out[out_n++] = (char)(0xE0u | (cp >> 12));
            out[out_n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[out_n++] = (char)(0x80u | (cp & 0x3Fu));
          }
        }
        break;
      }
      default:
        out[out_n++] = e;
        break;
      }
    } else {
      out[out_n++] = ch;
    }
  }
  free(out);
  return NULL;
}

static inline pb_json *pb_j_parse_value(pb_jcur *c);

static inline pb_json *pb_j_parse_array(pb_jcur *c) {
  c->pos++; // skip '['
  pb_json *arr = (pb_json *)calloc(1, sizeof(pb_json));
  if (!arr)
    return NULL;
  arr->type = PB_J_ARR;
  size_t cap = 0;
  pb_j_skip(c);
  if (c->pos < c->len && c->s[c->pos] == ']') {
    c->pos++;
    return arr;
  }
  while (c->pos < c->len) {
    pb_json *it = pb_j_parse_value(c);
    if (!it) {
      pb_json_free(arr);
      return NULL;
    }
    if (arr->item_count == cap) {
      cap = cap ? cap * 2 : 8;
      pb_json **ni = (pb_json **)realloc(arr->items, cap * sizeof(pb_json *));
      if (!ni) {
        pb_json_free(it);
        pb_json_free(arr);
        return NULL;
      }
      arr->items = ni;
    }
    arr->items[arr->item_count++] = it;
    pb_j_skip(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      pb_j_skip(c);
      if (c->pos < c->len && c->s[c->pos] == ']') {
        c->pos++;
        return arr;
      }
      continue;
    }
    if (c->pos < c->len && c->s[c->pos] == ']') {
      c->pos++;
      return arr;
    }
    pb_json_free(arr);
    return NULL;
  }
  pb_json_free(arr);
  return NULL;
}

static inline pb_json *pb_j_parse_object(pb_jcur *c) {
  c->pos++; // skip '{'
  pb_json *obj = (pb_json *)calloc(1, sizeof(pb_json));
  if (!obj)
    return NULL;
  obj->type = PB_J_OBJ;
  size_t cap = 0;
  pb_j_skip(c);
  if (c->pos < c->len && c->s[c->pos] == '}') {
    c->pos++;
    return obj;
  }
  while (c->pos < c->len) {
    char *k = pb_j_parse_string(c);
    if (!k) {
      pb_json_free(obj);
      return NULL;
    }
    pb_j_skip(c);
    if (c->pos >= c->len || c->s[c->pos] != ':') {
      free(k);
      pb_json_free(obj);
      return NULL;
    }
    c->pos++;
    pb_json *v = pb_j_parse_value(c);
    if (!v) {
      free(k);
      pb_json_free(obj);
      return NULL;
    }
    if (obj->kv_count == cap) {
      cap = cap ? cap * 2 : 8;
      pb_json_kv *nk =
          (pb_json_kv *)realloc(obj->kvs, cap * sizeof(pb_json_kv));
      if (!nk) {
        free(k);
        pb_json_free(v);
        pb_json_free(obj);
        return NULL;
      }
      obj->kvs = nk;
    }
    obj->kvs[obj->kv_count].key = k;
    obj->kvs[obj->kv_count].val = v;
    obj->kv_count++;
    pb_j_skip(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      pb_j_skip(c);
      if (c->pos < c->len && c->s[c->pos] == '}') {
        c->pos++;
        return obj;
      }
      continue;
    }
    if (c->pos < c->len && c->s[c->pos] == '}') {
      c->pos++;
      return obj;
    }
    pb_json_free(obj);
    return NULL;
  }
  pb_json_free(obj);
  return NULL;
}

static inline pb_json *pb_j_parse_value(pb_jcur *c) {
  if (c->depth > 48)
    return NULL;
  pb_j_skip(c);
  if (c->pos >= c->len)
    return NULL;
  char ch = c->s[c->pos];
  if (ch == '{') {
    c->depth++;
    pb_json *r = pb_j_parse_object(c);
    c->depth--;
    return r;
  }
  if (ch == '[') {
    c->depth++;
    pb_json *r = pb_j_parse_array(c);
    c->depth--;
    return r;
  }
  if (ch == '"') {
    char *s = pb_j_parse_string(c);
    if (!s)
      return NULL;
    pb_json *r = (pb_json *)calloc(1, sizeof(pb_json));
    if (!r) {
      free(s);
      return NULL;
    }
    r->type = PB_J_STR;
    r->sval = s;
    return r;
  }
  if (c->pos + 4 <= c->len && memcmp(c->s + c->pos, "true", 4) == 0) {
    c->pos += 4;
    pb_json *r = (pb_json *)calloc(1, sizeof(pb_json));
    if (r) { r->type = PB_J_BOOL; r->bval = 1; }
    return r;
  }
  if (c->pos + 5 <= c->len && memcmp(c->s + c->pos, "false", 5) == 0) {
    c->pos += 5;
    pb_json *r = (pb_json *)calloc(1, sizeof(pb_json));
    if (r) { r->type = PB_J_BOOL; r->bval = 0; }
    return r;
  }
  if (c->pos + 4 <= c->len && memcmp(c->s + c->pos, "null", 4) == 0) {
    c->pos += 4;
    pb_json *r = (pb_json *)calloc(1, sizeof(pb_json));
    if (r) r->type = PB_J_NULL;
    return r;
  }
  if (ch == '-' || (ch >= '0' && ch <= '9')) {
    char *endp = NULL;
    double n = strtod(c->s + c->pos, &endp);
    if (endp == c->s + c->pos)
      return NULL;
    c->pos = (size_t)(endp - c->s);
    pb_json *r = (pb_json *)calloc(1, sizeof(pb_json));
    if (r) { r->type = PB_J_NUM; r->nval = n; }
    return r;
  }
  return NULL;
}

static inline pb_json *pb_json_parse(const char *text, size_t len) {
  if (!text)
    return NULL;
  // Strip UTF-8 BOM if present.
  if (len >= 3 && (unsigned char)text[0] == 0xEF &&
      (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
    text += 3;
    len -= 3;
  }
  pb_jcur c = {text, len, 0, 0};
  return pb_j_parse_value(&c);
}

static inline const pb_json *pb_json_get(const pb_json *obj, const char *key) {
  if (!obj || obj->type != PB_J_OBJ || !key)
    return NULL;
  for (size_t i = 0; i < obj->kv_count; ++i) {
    if (strcmp(obj->kvs[i].key, key) == 0)
      return obj->kvs[i].val;
  }
  return NULL;
}

static inline const char *pb_json_str(const pb_json *v) {
  return (v && v->type == PB_J_STR && v->sval) ? v->sval : NULL;
}

static inline char *pb_ext_read_file_text(const char *path, size_t *out_len) {
  if (out_len)
    *out_len = 0;
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return NULL;
  }
  long sz = ftell(f);
  if (sz < 0 || sz > 16 * 1024 * 1024) {
    fclose(f);
    return NULL;
  }
  rewind(f);
  char *buf = (char *)malloc((size_t)sz + 1);
  if (!buf) {
    fclose(f);
    return NULL;
  }
  size_t n = fread(buf, 1, (size_t)sz, f);
  fclose(f);
  buf[n] = '\0';
  if (out_len)
    *out_len = n;
  return buf;
}

// ---- WebExtension Match Pattern Engine (MDN / Mozilla spec) ----------------

static inline int pb_ext_wildcard_match(const char *pat, const char *str) {
  const char *star = NULL;
  const char *ss = str;
  while (*str) {
    if (*pat == '*') {
      star = pat++;
      ss = str;
    } else if (*pat == *str) {
      pat++;
      str++;
    } else if (star) {
      pat = star + 1;
      str = ++ss;
    } else {
      return 0;
    }
  }
  while (*pat == '*')
    pat++;
  return *pat == '\0';
}

static inline int pb_ext_match_pattern(const char *pattern, const char *url) {
  if (!pattern || !url || pattern[0] == '\0' || url[0] == '\0')
    return 0;
  if (strcmp(pattern, "<all_urls>") == 0) {
    return strncmp(url, "http://", 7) == 0 ||
           strncmp(url, "https://", 8) == 0 ||
           strncmp(url, "ws://", 5) == 0 ||
           strncmp(url, "wss://", 6) == 0 ||
           strncmp(url, "file://", 7) == 0 ||
           strncmp(url, "ftp://", 6) == 0;
  }
  const char *p_sep = strstr(pattern, "://");
  const char *u_sep = strstr(url, "://");
  if (!p_sep || !u_sep)
    return 0;

  // Scheme check ("*" matches http, https, ws, and wss per Firefox WebExtensions).
  size_t ps_len = (size_t)(p_sep - pattern);
  size_t us_len = (size_t)(u_sep - url);
  if (ps_len == 1 && pattern[0] == '*') {
    if (!((us_len == 4 && memcmp(url, "http", 4) == 0) ||
          (us_len == 5 && memcmp(url, "https", 5) == 0) ||
          (us_len == 2 && memcmp(url, "ws", 2) == 0) ||
          (us_len == 3 && memcmp(url, "wss", 3) == 0)))
      return 0;
  } else {
    if (ps_len != us_len || strncasecmp(pattern, url, ps_len) != 0)
      return 0;
  }

  // Host & path split.
  const char *p_host = p_sep + 3;
  const char *p_path = strchr(p_host, '/');
  if (!p_path)
    return 0;
  size_t ph_len = (size_t)(p_path - p_host);

  const char *u_host = u_sep + 3;
  const char *u_path = strchr(u_host, '/');
  const char *u_host_end = u_path ? u_path : (u_host + strlen(u_host));
  // Strip optional :port from URL host when comparing against match pattern host.
  const char *u_colon = (const char *)memchr(u_host, ':', (size_t)(u_host_end - u_host));
  size_t uh_len = (size_t)((u_colon ? u_colon : u_host_end) - u_host);

  char ph[256] = "", uh[256] = "";
  if (ph_len >= sizeof(ph) || uh_len >= sizeof(uh))
    return 0;
  for (size_t i = 0; i < ph_len; ++i) ph[i] = (char)tolower((unsigned char)p_host[i]);
  for (size_t i = 0; i < uh_len; ++i) uh[i] = (char)tolower((unsigned char)u_host[i]);

  if (strcmp(ph, "*") == 0) {
    // Matches any host.
  } else if (strncmp(ph, "*.", 2) == 0) {
    const char *suf = ph + 2;
    size_t slen = strlen(suf);
    if (uh_len < slen)
      return 0;
    if (strcmp(uh + (uh_len - slen), suf) != 0)
      return 0;
    if (uh_len != slen && uh[uh_len - slen - 1] != '.')
      return 0;
  } else {
    if (strcmp(ph, uh) != 0)
      return 0;
  }

  const char *actual_path = u_path ? u_path : "/";
  return pb_ext_wildcard_match(p_path, actual_path);
}

// ---- Firefox Extension Manifest Data Structures ----------------------------

typedef struct pb_ext_content_script {
  char matches[PB_EXT_MAX_CS_ITEMS][256];
  int match_count;
  char exclude_matches[PB_EXT_MAX_CS_ITEMS][256];
  int exclude_count;
  char js[PB_EXT_MAX_CS_ITEMS][256];
  int js_count;
  char css[PB_EXT_MAX_CS_ITEMS][256];
  int css_count;
  int run_at; // 0=document_idle, 1=document_end, 2=document_start
  int all_frames;
} pb_ext_content_script;

typedef enum pb_dnr_action {
  PB_DNR_BLOCK = 1,
  PB_DNR_REDIRECT = 2,
  PB_DNR_ALLOW = 3,
  PB_DNR_UPGRADE_SCHEME = 4,
} pb_dnr_action;

enum {
  PB_DNR_RT_MAIN_FRAME = 1u << 0,
  PB_DNR_RT_SUB_FRAME = 1u << 1,
  PB_DNR_RT_STYLESHEET = 1u << 2,
  PB_DNR_RT_SCRIPT = 1u << 3,
  PB_DNR_RT_IMAGE = 1u << 4,
  PB_DNR_RT_FONT = 1u << 5,
  PB_DNR_RT_XMLHTTPREQUEST = 1u << 6,
  PB_DNR_RT_PING = 1u << 7,
  PB_DNR_RT_MEDIA = 1u << 8,
  PB_DNR_RT_WEBSOCKET = 1u << 9,
  PB_DNR_RT_OTHER = 1u << 10,
};

typedef struct pb_ext_dnr_rule {
  int id;
  int priority;
  pb_dnr_action action;
  char url_filter[256];
  char redirect_url[512];
  char request_domain[256];            // pipe-separated list of requestDomains
  char excluded_domains[256];          // pipe-separated excludedRequestDomains
  char initiator_domains[256];         // pipe-separated initiatorDomains
  char excluded_initiator_domains[256];// pipe-separated excludedInitiatorDomains
  int domain_type;                     // 0=any, 1=firstParty, 2=thirdParty
  unsigned int resource_types_mask;    // 0=any, else PB_DNR_RT_* bitmask
  unsigned int excluded_resource_mask; // PB_DNR_RT_* bitmask to exclude
  int is_substring_domain;             // "||domain.com" Adblock/DNR style
} pb_ext_dnr_rule;

typedef struct pb_ext_manifest {
  char uuid[64];       // DNS-safe lowercase host for moz-extension://<uuid>/
  char gecko_id[192];  // browser_specific_settings.gecko.id or fallback
  char name[256];
  char version[64];
  char description[512];
  char default_locale[32];
  char dir[PATH_MAX];
  int manifest_version; // 2 or 3

  char background_page[256];
  char background_scripts[PB_EXT_MAX_BG_SCRIPTS][256];
  int background_script_count;
  char background_service_worker[256];
  int background_is_module;

  char action_title[256];
  char action_popup[256];
  char action_icon[256];
  char options_page[256];
  char icon_path[256];

  char permissions[PB_EXT_MAX_PERMS][128];
  int permission_count;

  pb_ext_content_script content_scripts[PB_EXT_MAX_CONTENT_SCRIPTS];
  int content_script_count;

  pb_ext_dnr_rule dnr_rules[PB_EXT_MAX_DNR_RULES];
  int dnr_rule_count;

  char web_accessible[PB_EXT_MAX_WAR][192];
  int web_accessible_count;
} pb_ext_manifest;

static inline void pb_ext_make_uuid(const char *seed, char *out,
                                    size_t out_cap) {
  // Deterministic 16-hex-char DNS-valid origin ID derived from FNV-1a 64-bit.
  uint64_t h1 = 14695981039346656037ULL;
  uint64_t h2 = 0x9e3779b97f4a7c15ULL;
  for (const unsigned char *p = (const unsigned char *)seed; p && *p; ++p) {
    h1 ^= *p;
    h1 *= 1099511628211ULL;
    h2 ^= (uint64_t)(*p) + 0x517cc1b727220a95ULL;
    h2 = (h2 << 13) | (h2 >> 51);
  }
  snprintf(out, out_cap, "%08x-%04x-%04x-%04x",
           (unsigned)(h1 >> 32), (unsigned)((h1 >> 16) & 0xFFFFu),
           (unsigned)(h1 & 0xFFFFu), (unsigned)(h2 & 0xFFFFu));
}

static inline void pb_ext_resolve_i18n(const char *raw, const pb_json *msgs,
                                       char *out, size_t out_cap) {
  if (!raw || !out || out_cap == 0)
    return;
  if (strncmp(raw, "__MSG_", 6) == 0 && msgs && msgs->type == PB_J_OBJ) {
    size_t rlen = strlen(raw);
    if (rlen > 8 && raw[rlen - 2] == '_' && raw[rlen - 1] == '_') {
      char key[128] = "";
      size_t klen = rlen - 8;
      if (klen < sizeof(key)) {
        memcpy(key, raw + 6, klen);
        key[klen] = '\0';
        for (size_t i = 0; i < msgs->kv_count; ++i) {
          if (strcasecmp(msgs->kvs[i].key, key) == 0) {
            const char *m = pb_json_str(pb_json_get(msgs->kvs[i].val, "message"));
            if (m && m[0] != '\0') {
              snprintf(out, out_cap, "%s", m);
              return;
            }
          }
        }
      }
    }
  }
  snprintf(out, out_cap, "%s", raw);
}

static inline void pb_ext_pick_icon(const pb_json *icons_obj, char *out,
                                    size_t out_cap) {
  if (!icons_obj || !out || out_cap == 0)
    return;
  if (icons_obj->type == PB_J_STR && icons_obj->sval) {
    snprintf(out, out_cap, "%s", icons_obj->sval);
    return;
  }
  if (icons_obj->type != PB_J_OBJ)
    return;
  static const char *const kPrefSizes[] = {"48", "64", "32", "96", "128", "16"};
  for (size_t i = 0; i < sizeof(kPrefSizes) / sizeof(kPrefSizes[0]); ++i) {
    const char *p = pb_json_str(pb_json_get(icons_obj, kPrefSizes[i]));
    if (p && p[0] != '\0') {
      snprintf(out, out_cap, "%s", p);
      return;
    }
  }
  if (icons_obj->kv_count > 0) {
    const char *p = pb_json_str(icons_obj->kvs[0].val);
    if (p && p[0] != '\0')
      snprintf(out, out_cap, "%s", p);
  }
}

static inline unsigned int pb_ext_dnr_rt_bit(const char *rt) {
  if (!rt || !rt[0])
    return 0u;
  if (strcmp(rt, "main_frame") == 0) return PB_DNR_RT_MAIN_FRAME;
  if (strcmp(rt, "sub_frame") == 0) return PB_DNR_RT_SUB_FRAME;
  if (strcmp(rt, "stylesheet") == 0) return PB_DNR_RT_STYLESHEET;
  if (strcmp(rt, "script") == 0) return PB_DNR_RT_SCRIPT;
  if (strcmp(rt, "image") == 0) return PB_DNR_RT_IMAGE;
  if (strcmp(rt, "font") == 0) return PB_DNR_RT_FONT;
  if (strcmp(rt, "xmlhttprequest") == 0) return PB_DNR_RT_XMLHTTPREQUEST;
  if (strcmp(rt, "ping") == 0) return PB_DNR_RT_PING;
  if (strcmp(rt, "media") == 0) return PB_DNR_RT_MEDIA;
  if (strcmp(rt, "websocket") == 0) return PB_DNR_RT_WEBSOCKET;
  return PB_DNR_RT_OTHER;
}

static inline void pb_ext_join_domain_array(const pb_json *arr, char *out,
                                            size_t cap) {
  if (!out || cap == 0)
    return;
  out[0] = '\0';
  if (!arr || arr->type != PB_J_ARR)
    return;
  size_t pos = 0;
  for (size_t i = 0; i < arr->item_count; ++i) {
    const char *d = pb_json_str(arr->items[i]);
    if (!d || !d[0])
      continue;
    size_t dl = strlen(d);
    if (pos + dl + (pos ? 1 : 0) + 1 >= cap)
      break;
    if (pos > 0)
      out[pos++] = '|';
    memcpy(out + pos, d, dl);
    pos += dl;
    out[pos] = '\0';
  }
}

static inline void pb_ext_load_dnr_file(const char *ext_dir,
                                        const char *rel_path,
                                        pb_ext_manifest *m) {
  if (!ext_dir || !rel_path || !m || m->dnr_rule_count >= PB_EXT_MAX_DNR_RULES)
    return;
  char full[PATH_MAX];
  snprintf(full, sizeof(full), "%s/%s", ext_dir,
           rel_path[0] == '/' ? (rel_path + 1) : rel_path);
  size_t len = 0;
  char *txt = pb_ext_read_file_text(full, &len);
  if (!txt)
    return;
  pb_json *arr = pb_json_parse(txt, len);
  free(txt);
  if (!arr || arr->type != PB_J_ARR) {
    pb_json_free(arr);
    return;
  }
  for (size_t i = 0;
       i < arr->item_count && m->dnr_rule_count < PB_EXT_MAX_DNR_RULES; ++i) {
    const pb_json *r = arr->items[i];
    if (!r || r->type != PB_J_OBJ)
      continue;
    const pb_json *act = pb_json_get(r, "action");
    const pb_json *cond = pb_json_get(r, "condition");
    const char *atype = pb_json_str(pb_json_get(act, "type"));
    if (!atype || !cond)
      continue;
    pb_ext_dnr_rule rule;
    memset(&rule, 0, sizeof(rule));
    const pb_json *jid = pb_json_get(r, "id");
    rule.id = (jid && jid->type == PB_J_NUM) ? (int)jid->nval : (int)(i + 1);
    const pb_json *jpri = pb_json_get(r, "priority");
    rule.priority = (jpri && jpri->type == PB_J_NUM) ? (int)jpri->nval : 1;

    if (strcmp(atype, "block") == 0) {
      rule.action = PB_DNR_BLOCK;
    } else if (strcmp(atype, "allow") == 0 ||
               strcmp(atype, "allowAllRequests") == 0) {
      rule.action = PB_DNR_ALLOW;
    } else if (strcmp(atype, "upgradeScheme") == 0) {
      rule.action = PB_DNR_UPGRADE_SCHEME;
    } else if (strcmp(atype, "redirect") == 0) {
      rule.action = PB_DNR_REDIRECT;
      const pb_json *redir = pb_json_get(act, "redirect");
      const char *rurl = pb_json_str(pb_json_get(redir, "url"));
      const char *rext = pb_json_str(pb_json_get(redir, "extensionPath"));
      if (rurl && rurl[0]) {
        snprintf(rule.redirect_url, sizeof(rule.redirect_url), "%s", rurl);
      } else if (rext && rext[0]) {
        snprintf(rule.redirect_url, sizeof(rule.redirect_url),
                 "moz-extension://%s/%s", m->uuid,
                 rext[0] == '/' ? (rext + 1) : rext);
      }
    } else {
      continue;
    }

    const char *uf = pb_json_str(pb_json_get(cond, "urlFilter"));
    if (uf && uf[0]) {
      if (strncmp(uf, "||", 2) == 0) {
        rule.is_substring_domain = 1;
        snprintf(rule.url_filter, sizeof(rule.url_filter), "%s", uf + 2);
        // Strip trailing '^' if present.
        size_t fl = strlen(rule.url_filter);
        if (fl > 0 && rule.url_filter[fl - 1] == '^')
          rule.url_filter[fl - 1] = '\0';
      } else {
        snprintf(rule.url_filter, sizeof(rule.url_filter), "%s", uf);
      }
    }
    pb_ext_join_domain_array(pb_json_get(cond, "requestDomains"),
                             rule.request_domain, sizeof(rule.request_domain));
    pb_ext_join_domain_array(pb_json_get(cond, "excludedRequestDomains"),
                             rule.excluded_domains,
                             sizeof(rule.excluded_domains));
    pb_ext_join_domain_array(pb_json_get(cond, "initiatorDomains"),
                             rule.initiator_domains,
                             sizeof(rule.initiator_domains));
    if (rule.initiator_domains[0] == '\0') {
      pb_ext_join_domain_array(pb_json_get(cond, "domains"),
                               rule.initiator_domains,
                               sizeof(rule.initiator_domains));
    }
    pb_ext_join_domain_array(pb_json_get(cond, "excludedInitiatorDomains"),
                             rule.excluded_initiator_domains,
                             sizeof(rule.excluded_initiator_domains));
    if (rule.excluded_initiator_domains[0] == '\0') {
      pb_ext_join_domain_array(pb_json_get(cond, "excludedDomains"),
                               rule.excluded_initiator_domains,
                               sizeof(rule.excluded_initiator_domains));
    }
    const char *dt = pb_json_str(pb_json_get(cond, "domainType"));
    if (dt) {
      if (strcmp(dt, "firstParty") == 0)
        rule.domain_type = 1;
      else if (strcmp(dt, "thirdParty") == 0)
        rule.domain_type = 2;
    }
    const pb_json *rts = pb_json_get(cond, "resourceTypes");
    if (rts && rts->type == PB_J_ARR) {
      for (size_t k = 0; k < rts->item_count; ++k)
        rule.resource_types_mask |= pb_ext_dnr_rt_bit(pb_json_str(rts->items[k]));
    }
    const pb_json *erts = pb_json_get(cond, "excludedResourceTypes");
    if (erts && erts->type == PB_J_ARR) {
      for (size_t k = 0; k < erts->item_count; ++k)
        rule.excluded_resource_mask |=
            pb_ext_dnr_rt_bit(pb_json_str(erts->items[k]));
    }
    if (rule.url_filter[0] != '\0' || rule.request_domain[0] != '\0' ||
        rule.initiator_domains[0] != '\0' || rule.resource_types_mask != 0u)
      m->dnr_rules[m->dnr_rule_count++] = rule;
  }
  pb_json_free(arr);
}

static inline int pb_ext_parse_manifest_dir(const char *ext_dir,
                                            pb_ext_manifest *out,
                                            char *err_buf, size_t err_cap) {
  if (!ext_dir || !out)
    return 0;
  memset(out, 0, sizeof(*out));
  snprintf(out->dir, sizeof(out->dir), "%s", ext_dir);

  char mpath[PATH_MAX];
  snprintf(mpath, sizeof(mpath), "%s/manifest.json", ext_dir);
  size_t mlen = 0;
  char *mtxt = pb_ext_read_file_text(mpath, &mlen);
  if (!mtxt) {
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "manifest.json not found in %s", ext_dir);
    return 0;
  }
  pb_json *root = pb_json_parse(mtxt, mlen);
  free(mtxt);
  if (!root || root->type != PB_J_OBJ) {
    pb_json_free(root);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Invalid JSON in manifest.json");
    return 0;
  }

  const pb_json *mv = pb_json_get(root, "manifest_version");
  out->manifest_version = (mv && mv->type == PB_J_NUM) ? (int)mv->nval : 2;
  if (out->manifest_version != 2 && out->manifest_version != 3)
    out->manifest_version = 2;

  const char *def_loc = pb_json_str(pb_json_get(root, "default_locale"));
  if (def_loc && def_loc[0])
    snprintf(out->default_locale, sizeof(out->default_locale), "%s", def_loc);

  // Load _locales/<locale>/messages.json if available.
  pb_json *msgs = NULL;
  if (out->default_locale[0] != '\0') {
    char lpath[PATH_MAX];
    snprintf(lpath, sizeof(lpath), "%s/_locales/%s/messages.json", ext_dir,
             out->default_locale);
    size_t llen = 0;
    char *ltxt = pb_ext_read_file_text(lpath, &llen);
    if (!ltxt) {
      snprintf(lpath, sizeof(lpath), "%s/_locales/en/messages.json", ext_dir);
      ltxt = pb_ext_read_file_text(lpath, &llen);
    }
    if (ltxt) {
      msgs = pb_json_parse(ltxt, llen);
      free(ltxt);
    }
  }

  const char *raw_name = pb_json_str(pb_json_get(root, "name"));
  if (!raw_name || raw_name[0] == '\0') {
    pb_json_free(msgs);
    pb_json_free(root);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "manifest.json missing required 'name' field");
    return 0;
  }
  pb_ext_resolve_i18n(raw_name, msgs, out->name, sizeof(out->name));

  const char *ver = pb_json_str(pb_json_get(root, "version"));
  snprintf(out->version, sizeof(out->version), "%s", ver ? ver : "1.0");

  const char *raw_desc = pb_json_str(pb_json_get(root, "description"));
  if (raw_desc)
    pb_ext_resolve_i18n(raw_desc, msgs, out->description,
                        sizeof(out->description));

  // Gecko Add-on ID: browser_specific_settings.gecko.id or applications.gecko.id
  const char *gid = NULL;
  const pb_json *bss = pb_json_get(root, "browser_specific_settings");
  if (bss)
    gid = pb_json_str(pb_json_get(pb_json_get(bss, "gecko"), "id"));
  if (!gid) {
    const pb_json *apps = pb_json_get(root, "applications");
    if (apps)
      gid = pb_json_str(pb_json_get(pb_json_get(apps, "gecko"), "id"));
  }
  if (gid && gid[0]) {
    snprintf(out->gecko_id, sizeof(out->gecko_id), "%s", gid);
  } else {
    // Generate stable gecko-style ID from extension name.
    char slug[96] = "";
    size_t si = 0;
    for (const char *p = out->name; *p && si + 1 < sizeof(slug); ++p) {
      if (isalnum((unsigned char)*p))
        slug[si++] = (char)tolower((unsigned char)*p);
      else if (si > 0 && slug[si - 1] != '-')
        slug[si++] = '-';
    }
    if (si == 0)
      snprintf(slug, sizeof(slug), "addon");
    snprintf(out->gecko_id, sizeof(out->gecko_id), "%s@progressive.local", slug);
  }
  pb_ext_make_uuid(out->gecko_id, out->uuid, sizeof(out->uuid));

  pb_ext_pick_icon(pb_json_get(root, "icons"), out->icon_path,
                   sizeof(out->icon_path));

  // Background scripts / page / service_worker (MV2 + MV3).
  const pb_json *bg = pb_json_get(root, "background");
  if (bg && bg->type == PB_J_OBJ) {
    const char *bpage = pb_json_str(pb_json_get(bg, "page"));
    if (bpage && bpage[0])
      snprintf(out->background_page, sizeof(out->background_page), "%s", bpage);
    const char *sw = pb_json_str(pb_json_get(bg, "service_worker"));
    if (sw && sw[0])
      snprintf(out->background_service_worker,
               sizeof(out->background_service_worker), "%s", sw);
    const char *btype = pb_json_str(pb_json_get(bg, "type"));
    if (btype && strcmp(btype, "module") == 0)
      out->background_is_module = 1;
    const pb_json *scripts = pb_json_get(bg, "scripts");
    if (scripts && scripts->type == PB_J_ARR) {
      for (size_t i = 0; i < scripts->item_count &&
                         out->background_script_count < PB_EXT_MAX_BG_SCRIPTS;
           ++i) {
        const char *sc = pb_json_str(scripts->items[i]);
        if (sc && sc[0]) {
          snprintf(out->background_scripts[out->background_script_count++], 256,
                   "%s", sc);
        }
      }
    }
  }

  // Toolbar action: browser_action (MV2), action (MV3), or page_action.
  const pb_json *act = pb_json_get(root, "browser_action");
  if (!act) act = pb_json_get(root, "action");
  if (!act) act = pb_json_get(root, "page_action");
  if (act && act->type == PB_J_OBJ) {
    const char *at = pb_json_str(pb_json_get(act, "default_title"));
    if (at && at[0])
      pb_ext_resolve_i18n(at, msgs, out->action_title,
                          sizeof(out->action_title));
    const char *ap = pb_json_str(pb_json_get(act, "default_popup"));
    if (ap && ap[0])
      snprintf(out->action_popup, sizeof(out->action_popup), "%s", ap);
    pb_ext_pick_icon(pb_json_get(act, "default_icon"), out->action_icon,
                     sizeof(out->action_icon));
  }
  if (out->action_title[0] == '\0')
    snprintf(out->action_title, sizeof(out->action_title), "%s", out->name);
  if (out->action_icon[0] == '\0' && out->icon_path[0] != '\0')
    snprintf(out->action_icon, sizeof(out->action_icon), "%s", out->icon_path);

  // Options page (options_ui.page or options_page).
  const pb_json *oui = pb_json_get(root, "options_ui");
  const char *op = oui ? pb_json_str(pb_json_get(oui, "page")) : NULL;
  if (!op)
    op = pb_json_str(pb_json_get(root, "options_page"));
  if (op && op[0])
    snprintf(out->options_page, sizeof(out->options_page), "%s", op);

  // Permissions + host_permissions.
  const pb_json *perms = pb_json_get(root, "permissions");
  if (perms && perms->type == PB_J_ARR) {
    for (size_t i = 0;
         i < perms->item_count && out->permission_count < PB_EXT_MAX_PERMS;
         ++i) {
      const char *ps = pb_json_str(perms->items[i]);
      if (ps && ps[0])
        snprintf(out->permissions[out->permission_count++], 128, "%s", ps);
    }
  }
  const pb_json *hperms = pb_json_get(root, "host_permissions");
  if (hperms && hperms->type == PB_J_ARR) {
    for (size_t i = 0;
         i < hperms->item_count && out->permission_count < PB_EXT_MAX_PERMS;
         ++i) {
      const char *ps = pb_json_str(hperms->items[i]);
      if (ps && ps[0])
        snprintf(out->permissions[out->permission_count++], 128, "%s", ps);
    }
  }

  // Content scripts.
  const pb_json *cs_arr = pb_json_get(root, "content_scripts");
  if (cs_arr && cs_arr->type == PB_J_ARR) {
    for (size_t i = 0; i < cs_arr->item_count &&
                       out->content_script_count < PB_EXT_MAX_CONTENT_SCRIPTS;
         ++i) {
      const pb_json *csj = cs_arr->items[i];
      if (!csj || csj->type != PB_J_OBJ)
        continue;
      pb_ext_content_script *cs =
          &out->content_scripts[out->content_script_count];
      const pb_json *ma = pb_json_get(csj, "matches");
      if (ma && ma->type == PB_J_ARR) {
        for (size_t k = 0; k < ma->item_count && cs->match_count < PB_EXT_MAX_CS_ITEMS; ++k) {
          const char *s = pb_json_str(ma->items[k]);
          if (s && s[0])
            snprintf(cs->matches[cs->match_count++], 256, "%s", s);
        }
      }
      const pb_json *ex = pb_json_get(csj, "exclude_matches");
      if (ex && ex->type == PB_J_ARR) {
        for (size_t k = 0; k < ex->item_count && cs->exclude_count < PB_EXT_MAX_CS_ITEMS; ++k) {
          const char *s = pb_json_str(ex->items[k]);
          if (s && s[0])
            snprintf(cs->exclude_matches[cs->exclude_count++], 256, "%s", s);
        }
      }
      const pb_json *jsa = pb_json_get(csj, "js");
      if (jsa && jsa->type == PB_J_ARR) {
        for (size_t k = 0; k < jsa->item_count && cs->js_count < PB_EXT_MAX_CS_ITEMS; ++k) {
          const char *s = pb_json_str(jsa->items[k]);
          if (s && s[0])
            snprintf(cs->js[cs->js_count++], 256, "%s", s);
        }
      }
      const pb_json *cssa = pb_json_get(csj, "css");
      if (cssa && cssa->type == PB_J_ARR) {
        for (size_t k = 0; k < cssa->item_count && cs->css_count < PB_EXT_MAX_CS_ITEMS; ++k) {
          const char *s = pb_json_str(cssa->items[k]);
          if (s && s[0])
            snprintf(cs->css[cs->css_count++], 256, "%s", s);
        }
      }
      const char *ra = pb_json_str(pb_json_get(csj, "run_at"));
      if (ra && strcmp(ra, "document_start") == 0)
        cs->run_at = 2;
      else if (ra && strcmp(ra, "document_end") == 0)
        cs->run_at = 1;
      else
        cs->run_at = 0;
      const pb_json *af = pb_json_get(csj, "all_frames");
      cs->all_frames = (af && af->type == PB_J_BOOL && af->bval) ? 1 : 0;
      if (cs->match_count > 0 && (cs->js_count > 0 || cs->css_count > 0))
        out->content_script_count++;
    }
  }

  // MV3 static declarative_net_request rulesets.
  const pb_json *dnr = pb_json_get(root, "declarative_net_request");
  const pb_json *rres = dnr ? pb_json_get(dnr, "rule_resources") : NULL;
  if (rres && rres->type == PB_J_ARR) {
    for (size_t i = 0; i < rres->item_count; ++i) {
      const pb_json *rs = rres->items[i];
      const pb_json *en = pb_json_get(rs, "enabled");
      if (en && en->type == PB_J_BOOL && !en->bval)
        continue;
      const char *rpath = pb_json_str(pb_json_get(rs, "path"));
      if (rpath && rpath[0])
        pb_ext_load_dnr_file(ext_dir, rpath, out);
    }
  }

  // web_accessible_resources (MV2 string[] or MV3 {resources:[]}[]).
  const pb_json *war = pb_json_get(root, "web_accessible_resources");
  if (war && war->type == PB_J_ARR) {
    for (size_t i = 0; i < war->item_count && out->web_accessible_count < PB_EXT_MAX_WAR; ++i) {
      const pb_json *it = war->items[i];
      if (it && it->type == PB_J_STR && it->sval && it->sval[0]) {
        snprintf(out->web_accessible[out->web_accessible_count++], 192, "%s",
                 it->sval[0] == '/' ? (it->sval + 1) : it->sval);
      } else if (it && it->type == PB_J_OBJ) {
        const pb_json *ra = pb_json_get(it, "resources");
        if (ra && ra->type == PB_J_ARR) {
          for (size_t k = 0; k < ra->item_count && out->web_accessible_count < PB_EXT_MAX_WAR; ++k) {
            const char *s = pb_json_str(ra->items[k]);
            if (s && s[0])
              snprintf(out->web_accessible[out->web_accessible_count++], 192, "%s",
                       s[0] == '/' ? (s + 1) : s);
          }
        }
      }
    }
  }

  pb_json_free(msgs);
  pb_json_free(root);
  return 1;
}

static inline int pb_ext_is_web_accessible(const pb_ext_manifest *m,
                                           const char *rel_path) {
  if (!m || !rel_path)
    return 0;
  const char *p = rel_path[0] == '/' ? (rel_path + 1) : rel_path;
  for (int i = 0; i < m->web_accessible_count; ++i) {
    if (pb_ext_wildcard_match(m->web_accessible[i], p))
      return 1;
  }
  return 0;
}

static inline int pb_ext_cs_matches_url(const pb_ext_content_script *cs,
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

static inline void pb_ext_extract_host_lower(const char *url, char *host,
                                             size_t cap) {
  if (!host || cap == 0)
    return;
  host[0] = '\0';
  if (!url)
    return;
  const char *sep = strstr(url, "://");
  const char *hs = sep ? (sep + 3) : url;
  size_t hi = 0;
  while (hs[hi] && hs[hi] != '/' && hs[hi] != '?' && hs[hi] != '#' &&
         hs[hi] != ':' && hi + 1 < cap) {
    host[hi] = (char)tolower((unsigned char)hs[hi]);
    hi++;
  }
  host[hi] = '\0';
}

static inline int pb_ext_host_in_pipe_list(const char *host, const char *list) {
  if (!host || !host[0] || !list || !list[0])
    return 0;
  size_t hl = strlen(host);
  const char *p = list;
  while (*p) {
    const char *bar = strchr(p, '|');
    size_t dl = bar ? (size_t)(bar - p) : strlen(p);
    if (dl > 0 && hl >= dl && strncasecmp(host + (hl - dl), p, dl) == 0 &&
        (hl == dl || host[hl - dl - 1] == '.')) {
      return 1;
    }
    if (!bar)
      break;
    p = bar + 1;
  }
  return 0;
}

static inline int pb_ext_same_site_hosts(const char *h1, const char *h2) {
  if (!h1 || !h1[0] || !h2 || !h2[0])
    return 1;
  if (strcasecmp(h1, h2) == 0)
    return 1;
  // Simple eTLD+1 approximation (last two labels).
  const char *d1 = strrchr(h1, '.');
  const char *d2 = strrchr(h2, '.');
  if (!d1 || !d2)
    return 0;
  while (d1 > h1 && *(d1 - 1) != '.')
    --d1;
  while (d2 > h2 && *(d2 - 1) != '.')
    --d2;
  return strcasecmp(d1, d2) == 0;
}

static inline int pb_ext_dnr_action_rank(int a) {
  // Tie-breaker order on equal priority per MDN/Chromium DNR specification:
  // allow > block > upgradeScheme > redirect.
  switch (a) {
  case PB_DNR_ALLOW: return 4;
  case PB_DNR_BLOCK: return 3;
  case PB_DNR_UPGRADE_SCHEME: return 2;
  case PB_DNR_REDIRECT: return 1;
  default: return 0;
  }
}

// Evaluates native MV3 DNR rules with optional initiator URL and resource type.
// Returns 0 (no match), PB_DNR_BLOCK, PB_DNR_ALLOW, PB_DNR_UPGRADE_SCHEME, or
// PB_DNR_REDIRECT (writing out_redirect).
static inline int pb_ext_eval_dnr_rules_ex(
    const pb_ext_dnr_rule *rules, int count, const char *url,
    const char *initiator_url, unsigned int resource_type_bit,
    char *out_redirect, size_t redir_cap) {
  if (!rules || count <= 0 || !url)
    return 0;
  int best_pri = -1;
  int best_action = 0;
  const char *best_redir = NULL;

  char host[256] = "";
  char init_host[256] = "";
  pb_ext_extract_host_lower(url, host, sizeof(host));
  if (initiator_url && initiator_url[0])
    pb_ext_extract_host_lower(initiator_url, init_host, sizeof(init_host));

  for (int i = 0; i < count; ++i) {
    const pb_ext_dnr_rule *r = &rules[i];
    if (r->priority < best_pri)
      continue;
    if (r->priority == best_pri &&
        pb_ext_dnr_action_rank((int)r->action) <=
            pb_ext_dnr_action_rank(best_action)) {
      continue;
    }
    int hit = 1;
    if (r->resource_types_mask != 0u && resource_type_bit != 0u &&
        (r->resource_types_mask & resource_type_bit) == 0u)
      hit = 0;
    if (hit && r->excluded_resource_mask != 0u && resource_type_bit != 0u &&
        (r->excluded_resource_mask & resource_type_bit) != 0u)
      hit = 0;
    if (hit && r->request_domain[0] != '\0' &&
        !pb_ext_host_in_pipe_list(host, r->request_domain))
      hit = 0;
    if (hit && r->excluded_domains[0] != '\0' &&
        pb_ext_host_in_pipe_list(host, r->excluded_domains))
      hit = 0;
    if (hit && r->initiator_domains[0] != '\0' &&
        !pb_ext_host_in_pipe_list(init_host, r->initiator_domains))
      hit = 0;
    if (hit && r->excluded_initiator_domains[0] != '\0' &&
        pb_ext_host_in_pipe_list(init_host, r->excluded_initiator_domains))
      hit = 0;
    if (hit && r->domain_type != 0 && init_host[0] != '\0') {
      int same = pb_ext_same_site_hosts(host, init_host);
      if (r->domain_type == 1 && !same)
        hit = 0;
      else if (r->domain_type == 2 && same)
        hit = 0;
    }
    if (hit && r->url_filter[0] != '\0') {
      if (r->is_substring_domain) {
        size_t hl = strlen(host), dl = strlen(r->url_filter);
        if (strchr(r->url_filter, '/') != NULL) {
          if (strstr(url, r->url_filter) == NULL)
            hit = 0;
        } else if (hl < dl ||
                   strcasecmp(host + (hl - dl), r->url_filter) != 0 ||
                   (hl != dl && host[hl - dl - 1] != '.')) {
          hit = 0;
        }
      } else {
        if (strstr(url, r->url_filter) == NULL)
          hit = 0;
      }
    }
    if (hit && r->action == PB_DNR_UPGRADE_SCHEME &&
        strncasecmp(url, "http://", 7) != 0)
      hit = 0;
    if (hit) {
      best_pri = r->priority;
      best_action = (int)r->action;
      best_redir = r->redirect_url;
    }
  }
  if (best_action == PB_DNR_UPGRADE_SCHEME && out_redirect && redir_cap > 8 &&
      strncasecmp(url, "http://", 7) == 0) {
    snprintf(out_redirect, redir_cap, "https://%s", url + 7);
    return PB_DNR_REDIRECT;
  }
  if (best_action == PB_DNR_REDIRECT && best_redir && out_redirect &&
      redir_cap > 0) {
    snprintf(out_redirect, redir_cap, "%s", best_redir);
  }
  return best_action;
}

static inline int pb_ext_eval_dnr_rules(const pb_ext_dnr_rule *rules, int count,
                                        const char *url, char *out_redirect,
                                        size_t redir_cap) {
  return pb_ext_eval_dnr_rules_ex(rules, count, url, NULL, 0u, out_redirect,
                                  redir_cap);
}

#endif // PB_EXT_MANIFEST_H
