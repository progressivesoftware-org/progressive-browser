// SPDX-License-Identifier: AGPL-3.0-only
// pb_nojs_net.h: pure-C11 HTTP/1.1 + HTTPS (OpenSSL TLS 1.2/1.3) networking
// stack for Progressive Browser's Zero-JS engine (pb-nojs). Supports HTTPS-Only,
// ETP tracker blocking, pb_image_filter.h, DNT/GPC, Referer trimming, HTTP
// proxies, gzip/deflate decompression, container-isolated cookie jars, and
// Android JNI X509TrustManager certificate verification.
#ifndef PB_NOJS_NET_H
#define PB_NOJS_NET_H

#include "pb_engine_capi.h"
#include "pb_features.h"
#include "pb_image_filter.h"
#include "pb_net_guard.h"
#include "pb_zip.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#if PB_ENABLE_TLS
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#endif

#if defined(__ANDROID__) && PB_ENABLE_TLS
// Implemented in src/android_runtime.cc via Android X509TrustManagerExtensions.
extern int pb_android_trusts(const unsigned char *const *certificates,
                             const size_t *sizes, size_t count,
                             const char *host, char *why, size_t capacity);
#endif

typedef struct pb_nojs_url {
  char scheme[16];
  char host[256];
  int port;
  char path[1536];
} pb_nojs_url;

typedef struct pb_nojs_response {
  int status;
  char final_url[2048];
  char content_type[128];
  char content_disposition[256];
  char error[256];
  uint8_t *body;
  size_t body_len;
  int upgraded_https;
  int blocked_tracker;
  int blocked_image;
  int blocked_local;
  int stripped_params;
} pb_nojs_response;

// ---- Per-Container In-Memory Cookie Jar ------------------------------------

#define PB_NOJS_MAX_CONTAINERS 5
#define PB_NOJS_MAX_COOKIES 64

typedef struct pb_nojs_cookie {
  char domain[128];
  char name[96];
  char value[512];
  int secure;
} pb_nojs_cookie;

static pthread_mutex_t g_nojs_cookie_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_nojs_cookie g_nojs_cookies[PB_NOJS_MAX_CONTAINERS][PB_NOJS_MAX_COOKIES];
static int g_nojs_cookie_counts[PB_NOJS_MAX_CONTAINERS] = {0};

static inline int pb_nojs_container_idx(const char *key) {
  if (!key || key[0] == '\0' || strcmp(key, "none") == 0) return 0;
  if (strcmp(key, "personal") == 0) return 1;
  if (strcmp(key, "work") == 0) return 2;
  if (strcmp(key, "banking") == 0) return 3;
  if (strcmp(key, "shopping") == 0) return 4;
  return 0;
}

static inline void pb_nojs_clear_cookies_jar(const char *container_key) {
  pthread_mutex_lock(&g_nojs_cookie_mu);
  if (!container_key || container_key[0] == '\0' ||
      strcmp(container_key, "all") == 0) {
    memset(g_nojs_cookie_counts, 0, sizeof(g_nojs_cookie_counts));
  } else {
    int idx = pb_nojs_container_idx(container_key);
    g_nojs_cookie_counts[idx] = 0;
  }
  pthread_mutex_unlock(&g_nojs_cookie_mu);
}

static inline void pb_nojs_store_set_cookie(int cidx, const char *req_host,
                                            const char *header_val) {
  if (cidx < 0 || cidx >= PB_NOJS_MAX_CONTAINERS || !req_host || !header_val)
    return;
  const char *eq = strchr(header_val, '=');
  if (!eq || eq == header_val)
    return;
  const char *semi = strchr(eq + 1, ';');
  size_t nlen = (size_t)(eq - header_val);
  size_t vlen = semi ? (size_t)(semi - (eq + 1)) : strlen(eq + 1);
  if (nlen == 0 || nlen >= 96 || vlen >= 512)
    return;
  char name[96], val[512], dom[128];
  memcpy(name, header_val, nlen);
  name[nlen] = '\0';
  memcpy(val, eq + 1, vlen);
  val[vlen] = '\0';
  snprintf(dom, sizeof(dom), "%s", req_host);
  int secure = 0;
  const char *p = semi;
  while (p && *p) {
    while (*p == ';' || *p == ' ' || *p == '\t') ++p;
    if (strncasecmp(p, "domain=", 7) == 0) {
      const char *ds = p + 7;
      if (*ds == '.') ++ds;
      const char *de = strchr(ds, ';');
      size_t dl = de ? (size_t)(de - ds) : strlen(ds);
      if (dl > 0 && dl < sizeof(dom)) {
        memcpy(dom, ds, dl);
        dom[dl] = '\0';
      }
    } else if (strncasecmp(p, "secure", 6) == 0) {
      secure = 1;
    }
    p = strchr(p, ';');
  }
  pthread_mutex_lock(&g_nojs_cookie_mu);
  int cnt = g_nojs_cookie_counts[cidx];
  for (int i = 0; i < cnt; ++i) {
    if (strcasecmp(g_nojs_cookies[cidx][i].domain, dom) == 0 &&
        strcmp(g_nojs_cookies[cidx][i].name, name) == 0) {
      snprintf(g_nojs_cookies[cidx][i].value, sizeof(g_nojs_cookies[cidx][i].value),
               "%s", val);
      g_nojs_cookies[cidx][i].secure = secure;
      pthread_mutex_unlock(&g_nojs_cookie_mu);
      return;
    }
  }
  if (cnt < PB_NOJS_MAX_COOKIES) {
    pb_nojs_cookie *ck = &g_nojs_cookies[cidx][cnt];
    snprintf(ck->domain, sizeof(ck->domain), "%s", dom);
    snprintf(ck->name, sizeof(ck->name), "%s", name);
    snprintf(ck->value, sizeof(ck->value), "%s", val);
    ck->secure = secure;
    g_nojs_cookie_counts[cidx]++;
  }
  pthread_mutex_unlock(&g_nojs_cookie_mu);
}

static inline void pb_nojs_build_cookie_header(int cidx, const char *host,
                                               int is_https, char *out,
                                               size_t cap) {
  out[0] = '\0';
  if (cidx < 0 || cidx >= PB_NOJS_MAX_CONTAINERS || !host || cap < 4)
    return;
  size_t hl = strlen(host);
  size_t pos = 0;
  pthread_mutex_lock(&g_nojs_cookie_mu);
  for (int i = 0; i < g_nojs_cookie_counts[cidx]; ++i) {
    const pb_nojs_cookie *ck = &g_nojs_cookies[cidx][i];
    if (ck->secure && !is_https)
      continue;
    size_t dl = strlen(ck->domain);
    if (hl < dl)
      continue;
    if (strcasecmp(host + (hl - dl), ck->domain) != 0)
      continue;
    if (hl > dl && host[hl - dl - 1] != '.')
      continue;
    int w = snprintf(out + pos, cap - pos, "%s%s=%s", pos ? "; " : "",
                     ck->name, ck->value);
    if (w > 0 && pos + (size_t)w < cap)
      pos += (size_t)w;
  }
  pthread_mutex_unlock(&g_nojs_cookie_mu);
}

// ---- URL Parsing, Relative Resolution & Tracker Check ----------------------

static inline int pb_nojs_is_tracker_host(const char *host, int level) {
  if (!host || level <= 0)
    return 0;
  static const char *const kTrackers[] = {
      "doubleclick.net", "googlesyndication.com", "google-analytics.com",
      "googletagmanager.com", "facebook.net", "connect.facebook.net",
      "scorecardresearch.com", "quantserve.com", "adnxs.com", "criteo.com",
      "taboola.com", "outbrain.com", "mc.yandex.ru", "hotjar.com",
      "mixpanel.com", "segment.io", "clarity.ms", "appsflyer.com",
      "branch.io", "adjust.com"};
  size_t hl = strlen(host);
  for (size_t i = 0; i < sizeof(kTrackers) / sizeof(kTrackers[0]); ++i) {
    size_t tl = strlen(kTrackers[i]);
    if (hl >= tl && strcasecmp(host + (hl - tl), kTrackers[i]) == 0 &&
        (hl == tl || host[hl - tl - 1] == '.'))
      return 1;
  }
  return 0;
}

static inline int pb_nojs_parse_url(const char *raw, pb_nojs_url *out) {
  if (!raw || !out)
    return 0;
  memset(out, 0, sizeof(*out));
  const char *sep = strstr(raw, "://");
  if (!sep)
    return 0;
  size_t slen = (size_t)(sep - raw);
  if (slen == 0 || slen >= sizeof(out->scheme))
    return 0;
  for (size_t i = 0; i < slen; ++i)
    out->scheme[i] = (char)tolower((unsigned char)raw[i]);
  out->scheme[slen] = '\0';

  const char *p = sep + 3;
  const char *slash = strchr(p, '/');
  const char *q = strchr(p, '?');
  const char *hash = strchr(p, '#');
  const char *host_end = p + strlen(p);
  if (slash && slash < host_end) host_end = slash;
  if (q && q < host_end) host_end = q;
  if (hash && hash < host_end) host_end = hash;

  // Strip optional userinfo@
  const char *at = memchr(p, '@', (size_t)(host_end - p));
  if (at)
    p = at + 1;

  // Handle IPv6 [::1]:port or host:port
  const char *colon = NULL;
  if (*p == '[') {
    const char *rb = memchr(p, ']', (size_t)(host_end - p));
    if (rb && rb + 1 < host_end && rb[1] == ':')
      colon = rb + 1;
  } else {
    colon = memchr(p, ':', (size_t)(host_end - p));
  }

  size_t hlen = colon ? (size_t)(colon - p) : (size_t)(host_end - p);
  if (hlen == 0 || hlen >= sizeof(out->host))
    return 0;
  if (hlen >= 2 && p[0] == '[' && p[hlen - 1] == ']') {
    memcpy(out->host, p + 1, hlen - 2);
    out->host[hlen - 2] = '\0';
  } else {
    for (size_t i = 0; i < hlen; ++i)
      out->host[i] = (char)tolower((unsigned char)p[i]);
    out->host[hlen] = '\0';
  }
  if (colon)
    out->port = atoi(colon + 1);
  if (out->port <= 0)
    out->port = (strcmp(out->scheme, "https") == 0) ? 443 : 80;

  // Path + query (strip #fragment for HTTP request)
  const char *path_end = hash ? hash : (raw + strlen(raw));
  if (host_end < path_end) {
    size_t plen = (size_t)(path_end - host_end);
    if (*host_end == '?') {
      if (plen + 2 >= sizeof(out->path)) plen = sizeof(out->path) - 2;
      out->path[0] = '/';
      memcpy(out->path + 1, host_end, plen);
      out->path[plen + 1] = '\0';
    } else {
      if (plen >= sizeof(out->path)) plen = sizeof(out->path) - 1;
      memcpy(out->path, host_end, plen);
      out->path[plen] = '\0';
    }
  } else {
    snprintf(out->path, sizeof(out->path), "/");
  }
  return 1;
}

static inline void pb_nojs_resolve_url(const char *base_url, const char *href,
                                       char *out, size_t cap) {
  if (!out || cap == 0)
    return;
  out[0] = '\0';
  if (!href)
    return;
  while (*href == ' ' || *href == '\t' || *href == '\r' || *href == '\n')
    ++href;
  if (href[0] == '\0' || strncasecmp(href, "javascript:", 11) == 0 ||
      strncasecmp(href, "data:", 5) == 0 || strncasecmp(href, "mailto:", 7) == 0)
    return;
  if (strstr(href, "://") != NULL) {
    snprintf(out, cap, "%s", href);
    return;
  }
  pb_nojs_url base;
  if (!pb_nojs_parse_url(base_url, &base)) {
    snprintf(out, cap, "%s", href);
    return;
  }
  char port_part[16] = "";
  int def_port = (strcmp(base.scheme, "https") == 0) ? 443 : 80;
  if (base.port != def_port)
    snprintf(port_part, sizeof(port_part), ":%d", base.port);
  if (href[0] == '/' && href[1] == '/') {
    snprintf(out, cap, "%s:%s", base.scheme, href);
  } else if (href[0] == '/') {
    snprintf(out, cap, "%s://%s%s%s", base.scheme, base.host, port_part, href);
  } else if (href[0] == '#') {
    snprintf(out, cap, "%s", base_url);
  } else {
    char dir[1536];
    snprintf(dir, sizeof(dir), "%s", base.path);
    char *q = strchr(dir, '?');
    if (q) *q = '\0';
    char *last = strrchr(dir, '/');
    if (last) last[1] = '\0';
    else snprintf(dir, sizeof(dir), "/");
    snprintf(out, cap, "%s://%s%s%s%s", base.scheme, base.host, port_part, dir,
             href);
  }
}

// ---- Gzip / Deflate HTTP Body Decompression (reusing pb_inflate_raw) -------

static inline int pb_nojs_gunzip(const uint8_t *src, size_t len,
                                 uint8_t **out_buf, size_t *out_len) {
  if (!src || len < 18u || src[0] != 0x1Fu || src[1] != 0x8Bu || src[2] != 8u)
    return 0;
  uint8_t flg = src[3];
  size_t pos = 10u;
  if (flg & 0x04u) { // FEXTRA
    if (pos + 2u > len) return 0;
    uint16_t xl = (uint16_t)(src[pos] | ((uint16_t)src[pos + 1u] << 8));
    pos += 2u + (size_t)xl;
  }
  if (flg & 0x08u) { // FNAME
    while (pos < len && src[pos] != 0) ++pos;
    if (pos < len) ++pos;
  }
  if (flg & 0x10u) { // FCOMMENT
    while (pos < len && src[pos] != 0) ++pos;
    if (pos < len) ++pos;
  }
  if (flg & 0x02u) // FHCRC
    pos += 2u;
  if (pos + 8u > len)
    return 0;

  uint32_t isize = (uint32_t)src[len - 4u] | ((uint32_t)src[len - 3u] << 8) |
                   ((uint32_t)src[len - 2u] << 16) | ((uint32_t)src[len - 1u] << 24);
  size_t cap = isize;
  if (cap < 4096u) cap = 4096u;
  if (cap > 8u * 1024u * 1024u) cap = 8u * 1024u * 1024u;
  uint8_t *dst = (uint8_t *)malloc(cap + 1u);
  if (!dst)
    return 0;
  size_t produced = 0;
  if (!pb_inflate_raw(src + pos, len - pos - 8u, dst, cap, &produced)) {
    free(dst);
    // Retry once with a larger cap in case isize wrapped or was small.
    if (cap < 8u * 1024u * 1024u) {
      cap = 8u * 1024u * 1024u;
      dst = (uint8_t *)malloc(cap + 1u);
      if (!dst) return 0;
      if (!pb_inflate_raw(src + pos, len - pos - 8u, dst, cap, &produced)) {
        free(dst);
        return 0;
      }
    } else {
      return 0;
    }
  }
  dst[produced] = '\0';
  *out_buf = dst;
  *out_len = produced;
  return 1;
}

static inline int pb_nojs_dechunk(const uint8_t *src, size_t len,
                                  uint8_t **out_buf, size_t *out_len) {
  uint8_t *dst = (uint8_t *)malloc(len + 1u);
  if (!dst)
    return 0;
  size_t pos = 0, out_n = 0;
  while (pos < len) {
    while (pos < len && (src[pos] == '\r' || src[pos] == '\n' || src[pos] == ' '))
      ++pos;
    if (pos >= len)
      break;
    size_t csz = 0;
    int digits = 0;
    while (pos < len) {
      char ch = (char)src[pos];
      if (ch >= '0' && ch <= '9') { csz = (csz << 4) | (size_t)(ch - '0'); digits++; pos++; }
      else if (ch >= 'a' && ch <= 'f') { csz = (csz << 4) | (size_t)(ch - 'a' + 10); digits++; pos++; }
      else if (ch >= 'A' && ch <= 'F') { csz = (csz << 4) | (size_t)(ch - 'A' + 10); digits++; pos++; }
      else break;
    }
    while (pos < len && src[pos] != '\n') ++pos;
    if (pos < len && src[pos] == '\n') ++pos;
    if (digits == 0 || csz == 0)
      break;
    if (pos + csz > len)
      csz = len - pos;
    memcpy(dst + out_n, src + pos, csz);
    out_n += csz;
    pos += csz;
  }
  dst[out_n] = '\0';
  *out_buf = dst;
  *out_len = out_n;
  return 1;
}

// ---- TLS Certificate Verification (Linux default store / Android JNI) ------

#if PB_ENABLE_TLS
#if defined(__ANDROID__)
static int pb_nojs_android_verify_cb(X509_STORE_CTX *xctx, void *arg) {
  const char *host = (const char *)arg;
  STACK_OF(X509) *chain = X509_STORE_CTX_get0_untrusted(xctx);
  X509 *leaf = X509_STORE_CTX_get0_cert(xctx);
  if (!leaf)
    return 0;
  int extra = chain ? sk_X509_num(chain) : 0;
  int total = 1 + extra;
  if (total > 16) total = 16;
  unsigned char *ders[16] = {NULL};
  size_t lens[16] = {0};
  int count = 0;
  int l0 = i2d_X509(leaf, &ders[count]);
  if (l0 > 0) {
    lens[count] = (size_t)l0;
    count++;
  }
  for (int i = 0; i < extra && count < 16; ++i) {
    X509 *c = sk_X509_value(chain, i);
    if (!c || c == leaf) continue;
    int li = i2d_X509(c, &ders[count]);
    if (li > 0) {
      lens[count] = (size_t)li;
      count++;
    }
  }
  char why[192] = "";
  int ok = pb_android_trusts((const unsigned char *const *)ders, lens,
                             (size_t)count, host ? host : "", why, sizeof(why));
  for (int i = 0; i < count; ++i)
    OPENSSL_free(ders[i]);
  return ok ? 1 : 0;
}
#endif
#endif

static inline int pb_nojs_tcp_connect(const char *host, int port,
                                      const pb_engine_policy *pol, char *err,
                                      size_t err_cap) {
  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  // #45: Optional strict IPv4-only mode to prevent IPv6 VPN leaks.
  hints.ai_family = (pol && pol->disable_ipv6) ? AF_INET : AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  int rc = getaddrinfo(host, port_s, &hints, &res);
  if (rc != 0 || !res) {
    snprintf(err, err_cap, "DNS lookup failed for %s (%s)", host,
             gai_strerror(rc));
    return -1;
  }
  int fd = -1;
  int blocked_rebind = 0;
  for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
    // #45: Socket-level DNS Rebinding protection — check resolved IP before
    // connect() so TTL=0 public domains cannot pivot to loopback/LAN/metadata.
    if (pol && pol->block_dns_rebinding) {
      char ip_str[INET6_ADDRSTRLEN] = "";
      if (ai->ai_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
        inet_ntop(AF_INET, &sin->sin_addr, ip_str, sizeof(ip_str));
      } else if (ai->ai_family == AF_INET6) {
        const struct sockaddr_in6 *sin6 =
            (const struct sockaddr_in6 *)ai->ai_addr;
        inet_ntop(AF_INET6, &sin6->sin6_addr, ip_str, sizeof(ip_str));
      }
      if (ip_str[0] != '\0' &&
          pb_net_is_private_resolved_ip(host, ip_str, pol)) {
        blocked_rebind = 1;
        continue;
      }
    }
    fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0)
      continue;
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
      break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  if (fd < 0) {
    if (blocked_rebind) {
      snprintf(err, err_cap,
               "Blocked DNS rebinding: public host %.120s resolved to private IP",
               host);
    } else {
      snprintf(err, err_cap, "Connection failed to %s:%d", host, port);
    }
  }
  return fd;
}

// Performs a complete HTTP/HTTPS GET with redirects, policy enforcement, and
// gzip/chunked decoding. Caller frees out->body.
static inline int pb_nojs_fetch(const char *raw_url, const char *referer,
                                int is_image, const char *container_key,
                                const pb_engine_policy *pol,
                                pb_nojs_response *out) {
  memset(out, 0, sizeof(*out));
  if (!raw_url || !raw_url[0]) {
    snprintf(out->error, sizeof(out->error), "Empty URL");
    return 0;
  }

  char cur_url[2048];
  snprintf(cur_url, sizeof(cur_url), "%s", raw_url);
  char prev_url[2048];
  snprintf(prev_url, sizeof(prev_url), "%s", referer ? referer : "");
  int cidx = pb_nojs_container_idx(container_key);

  for (int hop = 0; hop < 6; ++hop) {
    // #5: Strip link-decoration tracking query params & unwrap bounce wrappers.
    if (pol && !is_image && pol->strip_tracking_params) {
      char cleaned[2048];
      int stripped = pb_net_clean_url(cur_url, cleaned, sizeof(cleaned), pol);
      if (stripped > 0) {
        snprintf(cur_url, sizeof(cur_url), "%s", cleaned);
        out->stripped_params += stripped;
      }
    }

    // #39: Global Offline Mode kill-switch.
    if (pol && pb_net_is_offline_blocked(cur_url, pol)) {
      snprintf(out->error, sizeof(out->error),
               "Blocked: Browser is in strict Offline Mode");
      return 0;
    }

    // #38 & #52: Block external schemes, embedded credentials & mixed content.
    if (pol && pb_net_is_blocked_external_scheme(cur_url, pol)) {
      out->blocked_local = 1;
      snprintf(out->error, sizeof(out->error),
               "Blocked external protocol URI scheme");
      return 0;
    }
    if (pol && pb_net_url_has_embedded_credentials(cur_url, pol)) {
      snprintf(out->error, sizeof(out->error),
               "Blocked phishing URL containing embedded user:pass@host");
      return 0;
    }
    if (pol && pb_net_is_mixed_content(prev_url, cur_url,
                                       (!is_image && hop == 0) ? 1 : 0, pol)) {
      snprintf(out->error, sizeof(out->error),
               "Blocked insecure mixed content subresource");
      return 0;
    }

    // #1: Block public origins/redirects from probing loopback or private LAN.
    if (pol &&
        pb_net_should_block_local_access(prev_url, cur_url,
                                         (!is_image && hop == 0) ? 1 : 0,
                                         pol)) {
      out->blocked_local = 1;
      snprintf(out->error, sizeof(out->error),
               "Blocked public access to local/LAN host");
      return 0;
    }

    pb_nojs_url u;
    if (!pb_nojs_parse_url(cur_url, &u)) {
      snprintf(out->error, sizeof(out->error), "Unsupported URL: %.200s", cur_url);
      return 0;
    }

    // HTTPS-Only upgrade for non-local HTTP URLs.
    if (pol && pol->https_only && strcmp(u.scheme, "http") == 0 &&
        strcmp(u.host, "localhost") != 0 && strncmp(u.host, "127.", 4) != 0 &&
        strcmp(u.host, "::1") != 0) {
      char upgraded[2064];
      snprintf(upgraded, sizeof(upgraded), "https://%.2039s", cur_url + 7);
      snprintf(cur_url, sizeof(cur_url), "%.2047s", upgraded);
      out->upgraded_https++;
      pb_nojs_parse_url(cur_url, &u);
    }

    int is_https = (strcmp(u.scheme, "https") == 0);
    if (!is_https && strcmp(u.scheme, "http") != 0) {
      snprintf(out->error, sizeof(out->error), "Unsupported scheme: %s", u.scheme);
      return 0;
    }

    // ETP tracker check for subresources (images, etc.).
    int etp = pol ? (pol->tracking_protection == 3
                         ? (pol->block_tracking_content ? 1 : 0)
                         : pol->tracking_protection)
                  : 0;
    if (is_image && etp > 0 && pb_nojs_is_tracker_host(u.host, etp)) {
      out->blocked_tracker = 1;
      snprintf(out->error, sizeof(out->error), "Blocked tracker");
      return 0;
    }

    // Shared pure-C11 image filter (Layer 1 URL/extension check).
    if (pol && is_image &&
        pb_image_filter_should_block_url(cur_url, PB_IMG_REQ_IMAGE, pol)) {
      out->blocked_image = 1;
      snprintf(out->error, sizeof(out->error), "Image blocked by format policy");
      return 0;
    }

#if !PB_ENABLE_TLS
    if (is_https) {
      snprintf(out->error, sizeof(out->error),
               "HTTPS unavailable: built with PB_ENABLE_TLS=OFF");
      return 0;
    }
#endif

    int fd = pb_nojs_tcp_connect(u.host, u.port, pol, out->error,
                                 sizeof(out->error));
    if (fd < 0)
      return 0;

#if PB_ENABLE_TLS
    SSL_CTX *sctx = NULL;
    SSL *ssl = NULL;
    if (is_https) {
      sctx = SSL_CTX_new(TLS_client_method());
      if (!sctx) {
        close(fd);
        snprintf(out->error, sizeof(out->error), "TLS context init failed");
        return 0;
      }
      // #59: Enforce strict TLS 1.3-only when requested, else TLS 1.2 minimum.
      SSL_CTX_set_min_proto_version(
          sctx, (pol && pol->tls_min_1_3) ? TLS1_3_VERSION : TLS1_2_VERSION);
      // #3: Disable TLS Session Tickets / Resumption tracking by default.
      if (!pol || pol->harden_tls_hsts_altsvc) {
        SSL_CTX_set_session_cache_mode(sctx, SSL_SESS_CACHE_OFF);
        SSL_CTX_set_options(sctx, SSL_OP_NO_TICKET);
      }
#if defined(__ANDROID__)
      SSL_CTX_set_verify(sctx, SSL_VERIFY_PEER, NULL);
      SSL_CTX_set_cert_verify_callback(sctx, pb_nojs_android_verify_cb,
                                       (void *)u.host);
#else
      SSL_CTX_set_default_verify_paths(sctx);
      SSL_CTX_set_verify(sctx, SSL_VERIFY_PEER, NULL);
#endif
      ssl = SSL_new(sctx);
      if (!ssl) {
        SSL_CTX_free(sctx);
        close(fd);
        snprintf(out->error, sizeof(out->error), "TLS session init failed");
        return 0;
      }
      SSL_set_tlsext_host_name(ssl, u.host);
#if !defined(__ANDROID__)
      SSL_set1_host(ssl, u.host);
#endif
      SSL_set_fd(ssl, fd);
      if (SSL_connect(ssl) != 1) {
        unsigned long e = ERR_get_error();
        char ebuf[160] = "";
        ERR_error_string_n(e, ebuf, sizeof(ebuf));
        snprintf(out->error, sizeof(out->error),
                 "TLS handshake/certificate failed for %.96s: %.110s", u.host, ebuf);
        SSL_free(ssl);
        SSL_CTX_free(sctx);
        close(fd);
        return 0;
      }
    }
#endif

    // Build privacy-hardened HTTP/1.1 GET request.
    char req[4096];
    char cookie_hdr[1024] = "";
    pb_nojs_build_cookie_header(cidx, u.host, is_https, cookie_hdr,
                                sizeof(cookie_hdr));
    char accept_hdr[256] =
        "text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.5";
    if (is_image) {
      if (!pol || !pb_image_filter_build_accept(pol, accept_hdr,
                                                sizeof(accept_hdr))) {
        snprintf(accept_hdr, sizeof(accept_hdr), "image/png,image/*;q=0.8");
      }
    }
    const char *lang =
        (pol && pol->accept_languages[0]) ? pol->accept_languages : "en-US,en";

    char port_hdr[16] = "";
    if (u.port != (is_https ? 443 : 80))
      snprintf(port_hdr, sizeof(port_hdr), ":%d", u.port);

    int rlen = snprintf(
        req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s%s\r\n"
        "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:136.0) Gecko/20100101 Firefox/136.0\r\n"
        "Accept: %s\r\n"
        "Accept-Language: %s\r\n"
        "Accept-Encoding: gzip, identity\r\n"
        "Connection: close\r\n",
        u.path, u.host, port_hdr, accept_hdr, lang);
    if (pol && pol->send_dnt && rlen > 0 && (size_t)rlen + 16 < sizeof(req))
      rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen, "DNT: 1\r\n");
    if (pol && pol->send_gpc && rlen > 0 && (size_t)rlen + 20 < sizeof(req))
      rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen, "Sec-GPC: 1\r\n");
    if (pb_net_should_inject_upgrade_insecure(cur_url, pol) && rlen > 0 &&
        (size_t)rlen + 32 < sizeof(req))
      rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen,
                       "Upgrade-Insecure-Requests: 1\r\n");
    if (referer && referer[0] && (!pol || pol->trim_referer < 2) &&
        rlen > 0 && (size_t)rlen + 256 < sizeof(req)) {
      if (pol && pol->trim_referer == 1) {
        pb_nojs_url ru;
        if (pb_nojs_parse_url(referer, &ru)) {
          rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen,
                           "Referer: %s://%s/\r\n", ru.scheme, ru.host);
        }
      } else {
        rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen,
                         "Referer: %.512s\r\n", referer);
      }
    }
    if (cookie_hdr[0] && rlen > 0 && (size_t)rlen + strlen(cookie_hdr) + 16 < sizeof(req))
      rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen, "Cookie: %s\r\n",
                       cookie_hdr);
    if (rlen > 0 && (size_t)rlen + 4 < sizeof(req))
      rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen, "\r\n");

    // Send request
    size_t sent = 0;
    int send_ok = 1;
    while (sent < (size_t)rlen) {
      ssize_t n = 0;
#if PB_ENABLE_TLS
      if (ssl) n = (ssize_t)SSL_write(ssl, req + sent, (int)((size_t)rlen - sent));
      else
#endif
        n = send(fd, req + sent, (size_t)rlen - sent, 0);
      if (n <= 0) { send_ok = 0; break; }
      sent += (size_t)n;
    }

    // Receive response (bounded at 4 MiB for Zero-JS safety)
    size_t raw_cap = 32768u, raw_len = 0;
    uint8_t *raw = send_ok ? (uint8_t *)malloc(raw_cap) : NULL;
    if (raw) {
      for (;;) {
        if (raw_len + 8192u > raw_cap) {
          if (raw_cap >= 4u * 1024u * 1024u)
            break;
          size_t nc = raw_cap * 2u;
          uint8_t *nb = (uint8_t *)realloc(raw, nc);
          if (!nb) break;
          raw = nb;
          raw_cap = nc;
        }
        ssize_t n = 0;
#if PB_ENABLE_TLS
        if (ssl) n = (ssize_t)SSL_read(ssl, raw + raw_len, (int)(raw_cap - raw_len - 1u));
        else
#endif
          n = recv(fd, raw + raw_len, raw_cap - raw_len - 1u, 0);
        if (n <= 0)
          break;
        raw_len += (size_t)n;
      }
      raw[raw_len] = '\0';
    }

#if PB_ENABLE_TLS
    if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); }
    if (sctx) SSL_CTX_free(sctx);
#endif
    close(fd);

    if (!raw || raw_len == 0) {
      free(raw);
      snprintf(out->error, sizeof(out->error), "Empty response from %.200s", u.host);
      return 0;
    }

    // Split headers & body
    uint8_t *sep = NULL;
    size_t sep_len = 4u;
    for (size_t i = 0; i + 3u < raw_len; ++i) {
      if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' &&
          raw[i + 3] == '\n') {
        sep = raw + i;
        break;
      }
    }
    if (!sep) {
      for (size_t i = 0; i + 1u < raw_len; ++i) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
          sep = raw + i;
          sep_len = 2u;
          break;
        }
      }
    }
    if (!sep) {
      free(raw);
      snprintf(out->error, sizeof(out->error), "Malformed HTTP response");
      return 0;
    }

    *sep = '\0';
    const char *hdr_block = (const char *)raw;
    const uint8_t *body_ptr = sep + sep_len;
    size_t body_len = raw_len - (size_t)(body_ptr - raw);

    // Parse status line
    int status = 0;
    const char *sp = strchr(hdr_block, ' ');
    if (sp) status = atoi(sp + 1);
    out->status = status;

    char location[1536] = "";
    int is_chunked = 0;
    int is_gzip = 0;
    out->content_type[0] = '\0';
    out->content_disposition[0] = '\0';

    const char *line = strchr(hdr_block, '\n');
    while (line && *line) {
      ++line;
      const char *nl = strchr(line, '\n');
      size_t ll = nl ? (size_t)(nl - line) : strlen(line);
      while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ')) --ll;
      if (ll > 0) {
        const char *col = memchr(line, ':', ll);
        if (col) {
          size_t kl = (size_t)(col - line);
          const char *vp = col + 1;
          size_t vl = ll - kl - 1u;
          while (vl > 0 && (*vp == ' ' || *vp == '\t')) { ++vp; --vl; }
          if (kl == 8 && strncasecmp(line, "Location", 8) == 0 && vl < sizeof(location)) {
            memcpy(location, vp, vl); location[vl] = '\0';
          } else if (kl == 12 && strncasecmp(line, "Content-Type", 12) == 0) {
            size_t cp = vl < sizeof(out->content_type) - 1 ? vl : sizeof(out->content_type) - 1;
            memcpy(out->content_type, vp, cp); out->content_type[cp] = '\0';
            char *sc = strchr(out->content_type, ';');
            if (sc) *sc = '\0';
          } else if (kl == 19 && strncasecmp(line, "Content-Disposition", 19) == 0) {
            size_t cp = vl < sizeof(out->content_disposition) - 1 ? vl : sizeof(out->content_disposition) - 1;
            memcpy(out->content_disposition, vp, cp); out->content_disposition[cp] = '\0';
          } else if (kl == 17 && strncasecmp(line, "Transfer-Encoding", 17) == 0) {
            if (vl >= 7 && strncasecmp(vp, "chunked", 7) == 0) is_chunked = 1;
          } else if (kl == 16 && strncasecmp(line, "Content-Encoding", 16) == 0) {
            if (vl >= 4 && strncasecmp(vp, "gzip", 4) == 0) is_gzip = 1;
          } else if (kl == 10 && strncasecmp(line, "Set-Cookie", 10) == 0) {
            // #5: Ignore cookies dropped by bounce-tracker redirectors.
            int drop_bounce =
                (pol && pol->block_bounce_tracking && status >= 300 &&
                 status < 400 && pb_net_is_bounce_tracker_host(u.host));
            if (!drop_bounce) {
              char tmpck[640];
              size_t cp = vl < sizeof(tmpck) - 1 ? vl : sizeof(tmpck) - 1;
              memcpy(tmpck, vp, cp); tmpck[cp] = '\0';
              pb_nojs_store_set_cookie(cidx, u.host, tmpck);
            }
          }
        }
      }
      line = nl;
    }

    // Handle HTTP redirects
    if ((status == 301 || status == 302 || status == 303 || status == 307 ||
         status == 308) && location[0] != '\0') {
      char next_url[2048];
      pb_nojs_resolve_url(cur_url, location, next_url, sizeof(next_url));
      free(raw);
      if (next_url[0] == '\0') {
        snprintf(out->error, sizeof(out->error), "Invalid redirect");
        return 0;
      }
      snprintf(prev_url, sizeof(prev_url), "%s", cur_url);
      snprintf(cur_url, sizeof(cur_url), "%s", next_url);
      continue;
    }

    // Layer 3 response MIME/Content-Disposition image filter check!
    if (pol && is_image &&
        pb_image_filter_should_block_response(out->content_type,
                                              out->content_disposition,
                                              PB_IMG_REQ_IMAGE, pol)) {
      free(raw);
      out->blocked_image = 1;
      snprintf(out->error, sizeof(out->error), "Image MIME blocked");
      return 0;
    }

    uint8_t *stage = NULL;
    size_t stage_len = 0;
    if (is_chunked) {
      if (!pb_nojs_dechunk(body_ptr, body_len, &stage, &stage_len)) {
        free(raw);
        snprintf(out->error, sizeof(out->error), "Chunked decode error");
        return 0;
      }
    } else {
      stage = (uint8_t *)malloc(body_len + 1u);
      if (!stage) {
        free(raw);
        snprintf(out->error, sizeof(out->error), "Out of memory");
        return 0;
      }
      memcpy(stage, body_ptr, body_len);
      stage[body_len] = '\0';
      stage_len = body_len;
    }
    free(raw);

    if (is_gzip && stage_len >= 18u) {
      uint8_t *unz = NULL;
      size_t unz_len = 0;
      if (pb_nojs_gunzip(stage, stage_len, &unz, &unz_len)) {
        free(stage);
        stage = unz;
        stage_len = unz_len;
      }
    }

    snprintf(out->final_url, sizeof(out->final_url), "%s", cur_url);
    out->body = stage;
    out->body_len = stage_len;
    return 1;
  }

  snprintf(out->error, sizeof(out->error), "Too many redirects");
  return 0;
}

#endif // PB_NOJS_NET_H
