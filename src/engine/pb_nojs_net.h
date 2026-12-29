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
#include "pb_filter_list.h"
#include "pb_image_filter.h"
#include "pb_net_guard.h"
#include "pb_sha256.h"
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
#include <time.h>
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
  char tls_version[32];
  char tls_cipher[64];
  char tls_subject[128];
  char tls_issuer[128];
  char tls_fingerprint[96];
} pb_nojs_response;

// ---- Per-Container In-Memory RFC 6265 + FPI Cookie Jar ---------------------

#define PB_NOJS_MAX_CONTAINERS 5
#define PB_NOJS_MAX_COOKIES 256

typedef struct pb_nojs_cookie {
  char site_etld1[128]; // First-Party Isolation top-site key
  char domain[128];
  char path[128];
  char name[96];
  char value[512];
  long long expires_epoch; // 0 = session cookie
  int secure;
  int http_only;
  int samesite; // 0=Lax, 1=Strict, 2=None
} pb_nojs_cookie;

typedef struct pb_nojs_proxy_endpoint {
  int kind; // 0=direct, 1=http, 2=socks5h (remote DNS / Tor .onion safe)
  char host[256];
  int port;
} pb_nojs_proxy_endpoint;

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

static inline void pb_nojs_etld1(const char *host, char *out, size_t cap) {
  if (!out || cap == 0)
    return;
  out[0] = '\0';
  if (!host || !host[0])
    return;
  const char *last = strrchr(host, '.');
  if (!last) {
    snprintf(out, cap, "%s", host);
    return;
  }
  const char *p = last;
  while (p > host && *(p - 1) != '.')
    --p;
  snprintf(out, cap, "%s", p);
}

static inline void pb_nojs_store_set_cookie_ex(int cidx,
                                               const char *top_site_host,
                                               const char *req_host,
                                               const char *header_val,
                                               int cookie_max_days) {
  if (cidx < 0 || cidx >= PB_NOJS_MAX_CONTAINERS || !req_host || !header_val)
    return;
  const char *eq = strchr(header_val, '=');
  if (!eq || eq == header_val)
    return;
  const char *semi = strchr(eq + 1, ';');
  while (header_val < eq && (*header_val == ' ' || *header_val == '\t'))
    ++header_val;
  size_t nlen = (size_t)(eq - header_val);
  size_t vlen = semi ? (size_t)(semi - (eq + 1)) : strlen(eq + 1);
  if (nlen == 0 || nlen >= 96 || vlen >= 512)
    return;
  char name[96], val[512], dom[128], path[128] = "/", site_key[128] = "";
  memcpy(name, header_val, nlen);
  name[nlen] = '\0';
  memcpy(val, eq + 1, vlen);
  val[vlen] = '\0';
  snprintf(dom, sizeof(dom), "%s", req_host);
  pb_nojs_etld1(top_site_host && top_site_host[0] ? top_site_host : req_host,
                site_key, sizeof(site_key));
  long long expires_epoch = 0;
  int secure = 0, http_only = 0, samesite = 0, delete_now = 0;
  const char *p = semi;
  while (p && *p) {
    while (*p == ';' || *p == ' ' || *p == '\t') ++p;
    if (strncasecmp(p, "domain=", 7) == 0) {
      const char *ds = p + 7;
      if (*ds == '.') ++ds;
      const char *de = strchr(ds, ';');
      size_t dl = de ? (size_t)(de - ds) : strlen(ds);
      while (dl > 0 && (ds[dl - 1] == ' ' || ds[dl - 1] == '\t')) --dl;
      if (dl > 0 && dl < sizeof(dom)) {
        char cand[128];
        memcpy(cand, ds, dl);
        cand[dl] = '\0';
        size_t rhl = strlen(req_host);
        // RFC 6265 domain-match check so a site cannot set cookies for sibling domains.
        if (rhl >= dl && strcasecmp(req_host + (rhl - dl), cand) == 0 &&
            (rhl == dl || req_host[rhl - dl - 1] == '.')) {
          snprintf(dom, sizeof(dom), "%s", cand);
        }
      }
    } else if (strncasecmp(p, "path=", 5) == 0) {
      const char *ps = p + 5;
      const char *pe = strchr(ps, ';');
      size_t pl = pe ? (size_t)(pe - ps) : strlen(ps);
      if (pl > 0 && pl < sizeof(path)) {
        memcpy(path, ps, pl);
        path[pl] = '\0';
      }
    } else if (strncasecmp(p, "max-age=", 8) == 0) {
      long long ma = strtoll(p + 8, NULL, 10);
      if (ma <= 0) {
        delete_now = 1;
      } else {
        if (cookie_max_days > 0) {
          long long cap_sec = (long long)cookie_max_days * 86400LL;
          if (ma > cap_sec)
            ma = cap_sec;
        }
        expires_epoch = (long long)time(NULL) + ma;
      }
    } else if (strncasecmp(p, "secure", 6) == 0) {
      secure = 1;
    } else if (strncasecmp(p, "httponly", 8) == 0) {
      http_only = 1;
    } else if (strncasecmp(p, "samesite=", 9) == 0) {
      if (strncasecmp(p + 9, "strict", 6) == 0) samesite = 1;
      else if (strncasecmp(p + 9, "none", 4) == 0) samesite = 2;
      else samesite = 0;
    }
    p = strchr(p, ';');
  }
  pthread_mutex_lock(&g_nojs_cookie_mu);
  int cnt = g_nojs_cookie_counts[cidx];
  for (int i = 0; i < cnt; ++i) {
    if (strcasecmp(g_nojs_cookies[cidx][i].site_etld1, site_key) == 0 &&
        strcasecmp(g_nojs_cookies[cidx][i].domain, dom) == 0 &&
        strcmp(g_nojs_cookies[cidx][i].name, name) == 0) {
      if (delete_now) {
        g_nojs_cookies[cidx][i] = g_nojs_cookies[cidx][cnt - 1];
        g_nojs_cookie_counts[cidx]--;
      } else {
        snprintf(g_nojs_cookies[cidx][i].value, sizeof(g_nojs_cookies[cidx][i].value),
                 "%s", val);
        snprintf(g_nojs_cookies[cidx][i].path, sizeof(g_nojs_cookies[cidx][i].path),
                 "%s", path);
        g_nojs_cookies[cidx][i].expires_epoch = expires_epoch;
        g_nojs_cookies[cidx][i].secure = secure;
        g_nojs_cookies[cidx][i].http_only = http_only;
        g_nojs_cookies[cidx][i].samesite = samesite;
      }
      pthread_mutex_unlock(&g_nojs_cookie_mu);
      return;
    }
  }
  if (!delete_now) {
    if (cnt >= PB_NOJS_MAX_COOKIES) {
      memmove(&g_nojs_cookies[cidx][0], &g_nojs_cookies[cidx][1],
              (size_t)(PB_NOJS_MAX_COOKIES - 1) * sizeof(pb_nojs_cookie));
      cnt = PB_NOJS_MAX_COOKIES - 1;
      g_nojs_cookie_counts[cidx] = cnt;
    }
    pb_nojs_cookie *ck = &g_nojs_cookies[cidx][cnt];
    memset(ck, 0, sizeof(*ck));
    snprintf(ck->site_etld1, sizeof(ck->site_etld1), "%s", site_key);
    snprintf(ck->domain, sizeof(ck->domain), "%s", dom);
    snprintf(ck->path, sizeof(ck->path), "%s", path);
    snprintf(ck->name, sizeof(ck->name), "%s", name);
    snprintf(ck->value, sizeof(ck->value), "%s", val);
    ck->expires_epoch = expires_epoch;
    ck->secure = secure;
    ck->http_only = http_only;
    ck->samesite = samesite;
    g_nojs_cookie_counts[cidx]++;
  }
  pthread_mutex_unlock(&g_nojs_cookie_mu);
}

static inline void pb_nojs_store_set_cookie(int cidx, const char *req_host,
                                            const char *header_val) {
  pb_nojs_store_set_cookie_ex(cidx, req_host, req_host, header_val, 0);
}

static inline void pb_nojs_build_cookie_header_ex(int cidx,
                                                  const char *top_site_host,
                                                  const char *host,
                                                  const char *req_path,
                                                  int is_https, char *out,
                                                  size_t cap) {
  out[0] = '\0';
  if (cidx < 0 || cidx >= PB_NOJS_MAX_CONTAINERS || !host || cap < 4)
    return;
  char site_key[128] = "";
  pb_nojs_etld1(top_site_host && top_site_host[0] ? top_site_host : host,
                site_key, sizeof(site_key));
  long long now = (long long)time(NULL);
  size_t hl = strlen(host);
  size_t pos = 0;
  pthread_mutex_lock(&g_nojs_cookie_mu);
  for (int i = 0; i < g_nojs_cookie_counts[cidx]; ++i) {
    const pb_nojs_cookie *ck = &g_nojs_cookies[cidx][i];
    if (ck->site_etld1[0] != '\0' && strcasecmp(ck->site_etld1, site_key) != 0)
      continue;
    if (ck->expires_epoch > 0 && ck->expires_epoch < now)
      continue;
    if (ck->secure && !is_https)
      continue;
    if (req_path && ck->path[0] == '/' &&
        strncmp(req_path, ck->path, strlen(ck->path)) != 0)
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

static inline void pb_nojs_build_cookie_header(int cidx, const char *host,
                                               int is_https, char *out,
                                               size_t cap) {
  pb_nojs_build_cookie_header_ex(cidx, host, host, "/", is_https, out, cap);
}

// ---- URL Parsing, Relative Resolution, Proxy & Tracker Check ---------------

static inline int pb_nojs_is_tracker_host(const char *host, int level) {
  // Unified 368-domain FNV-1a 64-bit hashed tracker check (zero plaintext
  // tracker domains in binary .rodata).
  return pb_net_is_tracker_host(host, level);
}

static inline int pb_nojs_parse_proxy(const char *spec,
                                      pb_nojs_proxy_endpoint *out) {
  if (!out)
    return 0;
  memset(out, 0, sizeof(*out));
  if (!spec || spec[0] == '\0')
    return 0;
  const char *p = spec;
  while (*p == ' ' || *p == '\t') ++p;
  if (strncasecmp(p, "socks5h://", 10) == 0) {
    out->kind = 2; p += 10;
  } else if (strncasecmp(p, "socks5://", 9) == 0) {
    out->kind = 2; p += 9;
  } else if (strncasecmp(p, "socks://", 8) == 0) {
    out->kind = 2; p += 8;
  } else if (strncasecmp(p, "https://", 8) == 0) {
    out->kind = 1; p += 8;
  } else if (strncasecmp(p, "http://", 7) == 0) {
    out->kind = 1; p += 7;
  } else {
    out->kind = 1;
  }
  const char *end = p;
  while (*end && *end != '/' && *end != ' ' && *end != '\t' && *end != ';')
    ++end;
  const char *colon = NULL;
  if (*p == '[') {
    const char *rb = (const char *)memchr(p, ']', (size_t)(end - p));
    if (!rb) return 0;
    size_t hl = (size_t)(rb - (p + 1));
    if (hl == 0 || hl >= sizeof(out->host)) return 0;
    memcpy(out->host, p + 1, hl);
    out->host[hl] = '\0';
    if (rb + 1 < end && rb[1] == ':') colon = rb + 1;
  } else {
    for (const char *q = p; q < end; ++q) {
      if (*q == ':') colon = q;
    }
    const char *hend = colon ? colon : end;
    size_t hl = (size_t)(hend - p);
    if (hl == 0 || hl >= sizeof(out->host)) return 0;
    memcpy(out->host, p, hl);
    out->host[hl] = '\0';
  }
  out->port = colon ? atoi(colon + 1) : (out->kind == 2 ? 9050 : 8080);
  if (out->port <= 0 || out->port > 65535)
    return 0;
  return 1;
}

static inline int pb_nojs_proxy_bypassed(const char *host, const char *bypass) {
  if (!host || !host[0] || !bypass || !bypass[0])
    return 0;
  const char *p = bypass;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') ++p;
    if (!*p) break;
    const char *e = p;
    while (*e && *e != ',' && *e != ';' && *e != ' ' && *e != '\t') ++e;
    size_t n = (size_t)(e - p);
    if (n > 0) {
      char tok[128];
      if (n >= sizeof(tok)) n = sizeof(tok) - 1;
      memcpy(tok, p, n);
      tok[n] = '\0';
      if (strcmp(tok, "<local>") == 0 && strchr(host, '.') == NULL)
        return 1;
      const char *t = tok;
      if (*t == '*') ++t;
      if (*t == '.') ++t;
      size_t tl = strlen(t), hl = strlen(host);
      if (tl > 0 && hl >= tl && strcasecmp(host + (hl - tl), t) == 0 &&
          (hl == tl || host[hl - tl - 1] == '.'))
        return 1;
    }
    p = e;
  }
  return 0;
}

static inline void pb_nojs_format_origin_referer(const pb_nojs_url *u,
                                                 char *out, size_t out_cap) {
  if (!out || out_cap == 0) return;
  out[0] = '\0';
  if (!u || !u->scheme[0] || !u->host[0]) return;
  int def_port = (strcmp(u->scheme, "https") == 0) ? 443 : 80;
  if (u->port > 0 && u->port != def_port)
    snprintf(out, out_cap, "%s://%s:%d/", u->scheme, u->host, u->port);
  else
    snprintf(out, out_cap, "%s://%s/", u->scheme, u->host);
}

static inline void pb_nojs_resolve_proxy(const pb_engine_policy *pol,
                                         const char *container_key,
                                         const char *target_host,
                                         pb_nojs_proxy_endpoint *out) {
  memset(out, 0, sizeof(*out));
  if (!pol) return;
  if (pb_nojs_proxy_bypassed(target_host, pol->proxy_bypass_list))
    return;
  if (container_key && container_key[0]) {
    const char *cproxy = pb_net_container_proxy_rule(pol, container_key);
    if (cproxy && cproxy[0] && pb_nojs_parse_proxy(cproxy, out)) {
      return;
    }
  }
  if (pol->proxy_mode == 3 && pol->proxy_server[0]) {
    pb_nojs_parse_proxy(pol->proxy_server, out);
  }
}

static inline int pb_nojs_socks5_handshake(int fd, const char *dest_host,
                                           int dest_port) {
  if (fd < 0 || !dest_host || !dest_host[0] || dest_port <= 0)
    return -1;
  size_t hlen = strlen(dest_host);
  if (hlen > 255) return -1;
  unsigned char greet[3] = {0x05, 0x01, 0x00};
  if (send(fd, greet, 3, 0) != 3) return -1;
  unsigned char gresp[2] = {0, 0};
  if (recv(fd, gresp, 2, MSG_WAITALL) != 2 || gresp[0] != 0x05 || gresp[1] != 0x00)
    return -1;
  unsigned char req[4 + 1 + 255 + 2];
  req[0] = 0x05;
  req[1] = 0x01; // CONNECT
  req[2] = 0x00;
  req[3] = 0x03; // DOMAINNAME (SOCKS5h: remote DNS resolution, Tor .onion safe)
  req[4] = (unsigned char)hlen;
  memcpy(req + 5, dest_host, hlen);
  req[5 + hlen] = (unsigned char)((dest_port >> 8) & 0xFF);
  req[6 + hlen] = (unsigned char)(dest_port & 0xFF);
  size_t rlen = 7 + hlen;
  if (send(fd, req, rlen, 0) != (ssize_t)rlen) return -1;
  unsigned char hdr[4] = {0};
  if (recv(fd, hdr, 4, MSG_WAITALL) != 4 || hdr[0] != 0x05 || hdr[1] != 0x00)
    return -1;
  size_t skip = 0;
  if (hdr[3] == 0x01) skip = 6;
  else if (hdr[3] == 0x04) skip = 18;
  else if (hdr[3] == 0x03) {
    unsigned char bl = 0;
    if (recv(fd, &bl, 1, MSG_WAITALL) != 1) return -1;
    skip = (size_t)bl + 2;
  } else return -1;
  unsigned char trash[260];
  if (skip > sizeof(trash) || recv(fd, trash, skip, MSG_WAITALL) != (ssize_t)skip)
    return -1;
  return 0;
}

static inline int pb_nojs_http_connect_tunnel(int fd, const char *dest_host,
                                              int dest_port) {
  char req[512];
  int n = snprintf(req, sizeof(req),
                   "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n"
                   "Proxy-Connection: keep-alive\r\n\r\n",
                   dest_host, dest_port, dest_host, dest_port);
  if (n <= 0 || (size_t)n >= sizeof(req)) return -1;
  if (send(fd, req, (size_t)n, 0) != (ssize_t)n) return -1;
  char resp[1024];
  size_t pos = 0;
  while (pos + 1 < sizeof(resp)) {
    ssize_t r = recv(fd, resp + pos, 1, 0);
    if (r <= 0) return -1;
    pos += (size_t)r;
    resp[pos] = '\0';
    if (pos >= 4 && memcmp(resp + pos - 4, "\r\n\r\n", 4) == 0) break;
  }
  return (strstr(resp, " 200 ") != NULL) ? 0 : -1;
}

// Build minimal RFC 1035 DNS wire query for DoH (RFC 8484).
static inline size_t pb_nojs_build_dns_query(const char *host, uint16_t qtype,
                                             unsigned char *out, size_t cap) {
  if (!host || !out || cap < 32) return 0;
  memset(out, 0, 12);
  out[2] = 0x01; // RD=1
  out[5] = 0x01; // QDCOUNT=1
  size_t pos = 12;
  const char *p = host;
  while (*p) {
    const char *dot = strchr(p, '.');
    size_t l = dot ? (size_t)(dot - p) : strlen(p);
    if (l == 0 || l > 63 || pos + 1 + l + 6 >= cap) return 0;
    out[pos++] = (unsigned char)l;
    memcpy(out + pos, p, l);
    pos += l;
    if (!dot) break;
    p = dot + 1;
  }
  out[pos++] = 0x00;
  out[pos++] = (unsigned char)(qtype >> 8);
  out[pos++] = (unsigned char)(qtype & 0xFF);
  out[pos++] = 0x00;
  out[pos++] = 0x01; // IN
  return pos;
}

static inline int pb_nojs_parse_dns_a(const unsigned char *buf, size_t len,
                                      char *ip_out, size_t ip_cap) {
  if (!buf || len < 12 || !ip_out || ip_cap < 16) return 0;
  uint16_t qd = (uint16_t)((buf[4] << 8) | buf[5]);
  uint16_t an = (uint16_t)((buf[6] << 8) | buf[7]);
  size_t pos = 12;
  for (uint16_t i = 0; i < qd; ++i) {
    while (pos < len) {
      unsigned char l = buf[pos];
      if (l == 0) { pos++; break; }
      if ((l & 0xC0u) == 0xC0u) { pos += 2; break; }
      pos += 1u + l;
    }
    pos += 4;
    if (pos > len) return 0;
  }
  for (uint16_t i = 0; i < an && pos + 12 <= len; ++i) {
    if ((buf[pos] & 0xC0u) == 0xC0u) pos += 2;
    else {
      while (pos < len && buf[pos] != 0) pos += 1u + buf[pos];
      if (pos < len) pos++;
    }
    if (pos + 10 > len) return 0;
    uint16_t rtype = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
    uint16_t rlen = (uint16_t)((buf[pos + 8] << 8) | buf[pos + 9]);
    pos += 10;
    if (pos + rlen > len) return 0;
    if (rtype == 1 && rlen == 4) {
      snprintf(ip_out, ip_cap, "%u.%u.%u.%u", (unsigned)buf[pos],
               (unsigned)buf[pos + 1], (unsigned)buf[pos + 2],
               (unsigned)buf[pos + 3]);
      return 1;
    }
    pos += rlen;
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

// ---- Live RFC 8484 DoH over HTTPS Resolver & Session TTL Cache -------------
#define PB_NOJS_DOH_CACHE_MAX 64

typedef struct pb_nojs_doh_entry {
  char host[128];
  char ip[48];
  long long expires;
} pb_nojs_doh_entry;

static pthread_mutex_t g_nojs_doh_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_nojs_doh_entry g_nojs_doh_cache[PB_NOJS_DOH_CACHE_MAX];
static int g_nojs_doh_count = 0;

static inline void pb_nojs_doh_clear_cache(void) {
  pthread_mutex_lock(&g_nojs_doh_mu);
  g_nojs_doh_count = 0;
  pthread_mutex_unlock(&g_nojs_doh_mu);
}

static inline int pb_nojs_doh_bootstrap_ip(const char *doh_host, char *ip_out,
                                           size_t cap) {
  if (!doh_host || !ip_out || cap < 16)
    return 0;
  if (strcasecmp(doh_host, "dns.mullvad.net") == 0) {
    snprintf(ip_out, cap, "194.242.2.2");
    return 1;
  }
  if (strcasecmp(doh_host, "base.dns.mullvad.net") == 0) {
    snprintf(ip_out, cap, "194.242.2.4");
    return 1;
  }
  if (strcasecmp(doh_host, "dns.quad9.net") == 0) {
    snprintf(ip_out, cap, "9.9.9.9");
    return 1;
  }
  if (strcasecmp(doh_host, "mozilla.cloudflare-dns.com") == 0 ||
      strcasecmp(doh_host, "cloudflare-dns.com") == 0) {
    snprintf(ip_out, cap, "1.1.1.1");
    return 1;
  }
  if (strcasecmp(doh_host, "dns.nextdns.io") == 0) {
    snprintf(ip_out, cap, "45.90.28.0");
    return 1;
  }
  return 0;
}

static inline int pb_nojs_tcp_connect_raw(const char *ip_or_host, int port,
                                          int ipv4_only) {
  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = ipv4_only ? AF_INET : AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  if (getaddrinfo(ip_or_host, port_s, &hints, &res) != 0 || !res)
    return -1;
  int fd = -1;
  for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
    fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0)
      continue;
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
      break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  return fd;
}

static inline int pb_nojs_doh_resolve_a(const char *host,
                                        const pb_engine_policy *pol,
                                        char *ip_out, size_t ip_cap) {
  if (!host || !host[0] || !pol || pol->doh_mode < 2 || !ip_out || ip_cap < 16)
    return 0;
  // Skip IP literals and local hosts
  struct in_addr v4;
  struct in6_addr v6;
  if (inet_pton(AF_INET, host, &v4) == 1 ||
      inet_pton(AF_INET6, host, &v6) == 1 ||
      pb_net_classify_host_name(host) != PB_HOST_PUBLIC)
    return 0;

  long long now = (long long)time(NULL);
  pthread_mutex_lock(&g_nojs_doh_mu);
  for (int i = 0; i < g_nojs_doh_count; ++i) {
    if (strcasecmp(g_nojs_doh_cache[i].host, host) == 0 &&
        g_nojs_doh_cache[i].expires > now) {
      snprintf(ip_out, ip_cap, "%s", g_nojs_doh_cache[i].ip);
      pthread_mutex_unlock(&g_nojs_doh_mu);
      return 1;
    }
  }
  pthread_mutex_unlock(&g_nojs_doh_mu);

#if PB_ENABLE_TLS
  const char *tmpl = pol->doh_template[0] ? pol->doh_template
                                          : "https://dns.mullvad.net/dns-query";
  pb_nojs_url du;
  if (!pb_nojs_parse_url(tmpl, &du) || strcmp(du.scheme, "https") != 0)
    return 0;
  char boot_ip[48] = "";
  const char *conn_host =
      pb_nojs_doh_bootstrap_ip(du.host, boot_ip, sizeof(boot_ip)) ? boot_ip
                                                                  : du.host;
  unsigned char qbuf[256];
  size_t qlen = pb_nojs_build_dns_query(host, 1, qbuf, sizeof(qbuf));
  if (qlen < 12)
    return 0;

  int fd = pb_nojs_tcp_connect_raw(conn_host, du.port > 0 ? du.port : 443, 1);
  if (fd < 0)
    return 0;
  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) {
    close(fd);
    return 0;
  }
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
#if defined(__ANDROID__)
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
  SSL_CTX_set_cert_verify_callback(ctx, pb_nojs_android_verify_cb,
                                   (void *)du.host);
#else
  SSL_CTX_set_default_verify_paths(ctx);
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
#endif
  SSL *ssl = SSL_new(ctx);
  if (!ssl) {
    SSL_CTX_free(ctx);
    close(fd);
    return 0;
  }
  SSL_set_tlsext_host_name(ssl, du.host);
#if !defined(__ANDROID__)
  SSL_set1_host(ssl, du.host);
#endif
  SSL_set_fd(ssl, fd);
  int ok = 0;
  if (SSL_connect(ssl) == 1) {
    char hdr[512];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "POST %s HTTP/1.1\r\nHost: %s\r\n"
        "Content-Type: application/dns-message\r\n"
        "Accept: application/dns-message\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        du.path[0] ? du.path : "/dns-query", du.host, qlen);
    if (hlen > 0 && SSL_write(ssl, hdr, hlen) == hlen &&
        SSL_write(ssl, qbuf, (int)qlen) == (int)qlen) {
      unsigned char resp[4096];
      size_t rtot = 0;
      while (rtot < sizeof(resp)) {
        int r = SSL_read(ssl, resp + rtot, (int)(sizeof(resp) - rtot));
        if (r <= 0)
          break;
        rtot += (size_t)r;
      }
      for (size_t i = 0; i + 4 < rtot; ++i) {
        if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '\r' &&
            resp[i + 3] == '\n') {
          if (pb_nojs_parse_dns_a(resp + i + 4, rtot - (i + 4), ip_out, ip_cap))
            ok = 1;
          break;
        }
      }
    }
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  SSL_CTX_free(ctx);
  close(fd);

  if (ok) {
    pthread_mutex_lock(&g_nojs_doh_mu);
    int slot = g_nojs_doh_count < PB_NOJS_DOH_CACHE_MAX
                   ? g_nojs_doh_count++
                   : (PB_NOJS_DOH_CACHE_MAX - 1);
    snprintf(g_nojs_doh_cache[slot].host, sizeof(g_nojs_doh_cache[slot].host),
             "%s", host);
    snprintf(g_nojs_doh_cache[slot].ip, sizeof(g_nojs_doh_cache[slot].ip), "%s",
             ip_out);
    g_nojs_doh_cache[slot].expires = now + 180;
    pthread_mutex_unlock(&g_nojs_doh_mu);
  }
  return ok;
#else
  return 0;
#endif
}

static pb_net_audit_ring g_pb_nojs_audit_ring;
static pthread_mutex_t g_pb_nojs_audit_mu = PTHREAD_MUTEX_INITIALIZER;

static inline void pb_nojs_audit_record(const char *reason, const char *url) {
  pthread_mutex_lock(&g_pb_nojs_audit_mu);
  pb_net_audit_record_ring(&g_pb_nojs_audit_ring, reason, url);
  pthread_mutex_unlock(&g_pb_nojs_audit_mu);
}

static inline int pb_nojs_audit_copy_recent(pb_engine_audit_entry *out,
                                            int max_count) {
  if (!out || max_count <= 0)
    return 0;
  pb_net_audit_entry tmp[PB_NET_AUDIT_CAP];
  int cap = max_count < PB_NET_AUDIT_CAP ? max_count : PB_NET_AUDIT_CAP;
  pthread_mutex_lock(&g_pb_nojs_audit_mu);
  int n = pb_net_audit_copy_recent(&g_pb_nojs_audit_ring, tmp, cap);
  pthread_mutex_unlock(&g_pb_nojs_audit_mu);
  for (int i = 0; i < n; ++i) {
    out[i].seq = tmp[i].seq;
    snprintf(out[i].reason, sizeof(out[i].reason), "%s", tmp[i].reason);
    snprintf(out[i].host, sizeof(out[i].host), "%s", tmp[i].host);
  }
  return n;
}

static inline void pb_nojs_audit_clear(void) {
  pthread_mutex_lock(&g_pb_nojs_audit_mu);
  pb_net_audit_clear_ring(&g_pb_nojs_audit_ring);
  pthread_mutex_unlock(&g_pb_nojs_audit_mu);
}

static inline int pb_nojs_tcp_connect(const char *host, int port,
                                      const pb_engine_policy *pol, char *err,
                                      size_t err_cap) {
  // Resolve via encrypted RFC 8484 DoH when doh_mode >= 2 (fail-closed on mode 3).
  char doh_ip[48] = "";
  const char *connect_target = host;
  if (pol && pol->doh_mode >= 2 &&
      pb_net_classify_host_name(host) == PB_HOST_PUBLIC) {
    if (pb_nojs_doh_resolve_a(host, pol, doh_ip, sizeof(doh_ip))) {
      if (pol->block_dns_rebinding &&
          pb_net_is_private_resolved_ip(host, doh_ip, pol)) {
        pb_nojs_audit_record("dns-rebinding", host);
        snprintf(err, err_cap,
                 "Blocked DoH DNS rebinding: %.120s resolved to private IP",
                 host);
        return -1;
      }
      connect_target = doh_ip;
    } else if (pol->doh_mode >= 3) {
      snprintf(err, err_cap,
               "DoH Max Protection (fail-closed): encrypted lookup failed for %.120s",
               host);
      return -1;
    }
  }

  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  // #45: Optional strict IPv4-only mode to prevent IPv6 VPN leaks.
  hints.ai_family = (pol && pol->disable_ipv6) ? AF_INET : AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  int rc = getaddrinfo(connect_target, port_s, &hints, &res);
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
      pb_nojs_audit_record("dns-rebinding", host);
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
      pb_nojs_audit_record("offline-mode", cur_url);
      snprintf(out->error, sizeof(out->error),
               "Blocked: Browser is in strict Offline Mode");
      return 0;
    }

    // #38 & #52: Block external schemes, embedded credentials & mixed content.
    if (pol && pb_net_is_blocked_external_scheme(cur_url, pol)) {
      out->blocked_local = 1;
      pb_nojs_audit_record("external-proto", cur_url);
      snprintf(out->error, sizeof(out->error),
               "Blocked external protocol URI scheme");
      return 0;
    }
    if (pol && pb_net_url_has_embedded_credentials(cur_url, pol)) {
      pb_nojs_audit_record("url-creds", cur_url);
      snprintf(out->error, sizeof(out->error),
               "Blocked phishing URL containing embedded user:pass@host");
      return 0;
    }
    if (pol && pb_net_is_mixed_content(prev_url, cur_url,
                                       (!is_image && hop == 0) ? 1 : 0, pol)) {
      pb_nojs_audit_record("mixed-content", cur_url);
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
      pb_nojs_audit_record("localhost-lna", cur_url);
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

    // ETP tracker check & native ABP/hosts filter list check.
    int etp = pol ? (pol->tracking_protection == 3
                         ? (pol->block_tracking_content ? 1 : 0)
                         : pol->tracking_protection)
                  : 0;
    if (is_image && etp > 0 && pb_nojs_is_tracker_host(u.host, etp)) {
      out->blocked_tracker = 1;
      pb_nojs_audit_record("tracker", cur_url);
      snprintf(out->error, sizeof(out->error), "Blocked tracker");
      return 0;
    }
    if (pb_fl_global_should_block(cur_url, prev_url,
                                  is_image ? PB_FL_RT_IMAGE
                                           : PB_FL_RT_MAIN_FRAME)) {
      out->blocked_tracker = 1;
      pb_nojs_audit_record("filter-list", cur_url);
      snprintf(out->error, sizeof(out->error),
               "Blocked by native ABP/hosts filter list");
      return 0;
    }

    // Shared pure-C11 image filter (Layer 1 URL/extension check).
    if (pol && is_image &&
        pb_image_filter_should_block_url(cur_url, PB_IMG_REQ_IMAGE, pol)) {
      out->blocked_image = 1;
      pb_nojs_audit_record("image-filter", cur_url);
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

    pb_nojs_proxy_endpoint proxy;
    pb_nojs_resolve_proxy(pol, container_key, u.host, &proxy);

    int fd = -1;
    if (proxy.kind == 2) {
      // RFC 1928 SOCKS5h proxy (remote DNS, Tor .onion safe!).
      fd = pb_nojs_tcp_connect(proxy.host, proxy.port, NULL, out->error,
                               sizeof(out->error));
      if (fd >= 0 && pb_nojs_socks5_handshake(fd, u.host, u.port) != 0) {
        close(fd);
        fd = -1;
        snprintf(out->error, sizeof(out->error),
                 "SOCKS5h handshake failed via %.120s:%d for %.120s",
                 proxy.host, proxy.port, u.host);
      }
    } else if (proxy.kind == 1) {
      fd = pb_nojs_tcp_connect(proxy.host, proxy.port, NULL, out->error,
                               sizeof(out->error));
      if (fd >= 0 && is_https &&
          pb_nojs_http_connect_tunnel(fd, u.host, u.port) != 0) {
        close(fd);
        fd = -1;
        snprintf(out->error, sizeof(out->error),
                 "HTTP CONNECT tunnel failed via %.120s:%d for %.120s",
                 proxy.host, proxy.port, u.host);
      }
    } else {
      size_t uhl = strlen(u.host);
      if (uhl > 6 && strcasecmp(u.host + uhl - 6, ".onion") == 0) {
        snprintf(out->error, sizeof(out->error),
                 "Refused direct .onion lookup — configure SOCKS5h proxy (e.g. socks5h://127.0.0.1:9050)");
        return 0;
      }
      if (pol && pol->proxy_fail_closed && pol->proxy_mode == 3 &&
          pol->proxy_server[0] != '\0') {
        snprintf(out->error, sizeof(out->error),
                 "Proxy fail-closed: invalid manual proxy specification");
        return 0;
      }
      fd = pb_nojs_tcp_connect(u.host, u.port, pol, out->error,
                               sizeof(out->error));
    }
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
      // Capture live TLS protocol, cipher, X.509 subject/issuer, and SHA-256
      // fingerprint for Progressive Browser's Certificate Inspector.
      const char *tv = SSL_get_version(ssl);
      const char *tc = SSL_get_cipher_name(ssl);
      if (tv) snprintf(out->tls_version, sizeof(out->tls_version), "%s", tv);
      if (tc) snprintf(out->tls_cipher, sizeof(out->tls_cipher), "%s", tc);
      X509 *cert = SSL_get_peer_certificate(ssl);
      if (cert) {
        X509_NAME *subj = X509_get_subject_name(cert);
        X509_NAME *iss = X509_get_issuer_name(cert);
        if (subj)
          X509_NAME_oneline(subj, out->tls_subject, (int)sizeof(out->tls_subject));
        if (iss)
          X509_NAME_oneline(iss, out->tls_issuer, (int)sizeof(out->tls_issuer));
        unsigned char md[32];
        unsigned int md_len = 0;
        if (X509_digest(cert, EVP_sha256(), md, &md_len) && md_len > 0) {
          size_t fp = 0;
          for (unsigned int bi = 0; bi < md_len && fp + 3 < sizeof(out->tls_fingerprint); ++bi) {
            fp += (size_t)snprintf(out->tls_fingerprint + fp,
                                   sizeof(out->tls_fingerprint) - fp,
                                   "%s%02X", bi ? ":" : "", (unsigned)md[bi]);
          }
          if (pb_tls_tofu_check(u.host, out->tls_fingerprint)) {
            pb_nojs_audit_record("tofu-mismatch", u.host);
            snprintf(out->tls_cipher + strlen(out->tls_cipher),
                     sizeof(out->tls_cipher) - strlen(out->tls_cipher),
                     " [TOFU CERT CHANGED!]");
          }
        }
        X509_free(cert);
      }
    }
#endif

    // Resolve First-Party Isolation top-level site host from referer on subresources.
    char top_host[256] = "";
    if (is_image && prev_url[0] != '\0') {
      pb_nojs_url ru;
      if (pb_nojs_parse_url(prev_url, &ru))
        snprintf(top_host, sizeof(top_host), "%s", ru.host);
    }
    if (top_host[0] == '\0')
      snprintf(top_host, sizeof(top_host), "%s", u.host);
    char req_e[128] = "", top_e[128] = "";
    pb_nojs_etld1(u.host, req_e, sizeof(req_e));
    pb_nojs_etld1(top_host, top_e, sizeof(top_e));
    int is_3p_cookie = (is_image && strcasecmp(req_e, top_e) != 0);

    // Build privacy-hardened HTTP/1.1 GET request.
    char req[4096];
    char cookie_hdr[1024] = "";
    if (!(is_3p_cookie && pol && pol->block_third_party_cookies)) {
      pb_nojs_build_cookie_header_ex(cidx, top_host, u.host, u.path, is_https,
                                     cookie_hdr, sizeof(cookie_hdr));
    }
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

    char req_target[2048];
    if (proxy.kind == 1 && !is_https) {
      snprintf(req_target, sizeof(req_target), "http://%s%s%s", u.host, port_hdr,
               u.path);
    } else {
      snprintf(req_target, sizeof(req_target), "%s", u.path);
    }

    int rlen = snprintf(
        req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s%s\r\n"
        "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:136.0) Gecko/20100101 Firefox/136.0\r\n"
        "Accept: %s\r\n"
        "Accept-Language: %s\r\n"
        "Accept-Encoding: gzip, identity\r\n"
        "Connection: close\r\n",
        req_target, u.host, port_hdr, accept_hdr, lang);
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
          int r_https = (strcmp(ru.scheme, "https") == 0);
          if (ru.port != (r_https ? 443 : 80)) {
            rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen,
                             "Referer: %s://%s:%d/\r\n", ru.scheme, ru.host,
                             ru.port);
          } else {
            rlen += snprintf(req + rlen, sizeof(req) - (size_t)rlen,
                             "Referer: %s://%s/\r\n", ru.scheme, ru.host);
          }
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
            if (!drop_bounce &&
                !(is_3p_cookie && pol && pol->block_third_party_cookies)) {
              char tmpck[640];
              size_t cp = vl < sizeof(tmpck) - 1 ? vl : sizeof(tmpck) - 1;
              memcpy(tmpck, vp, cp); tmpck[cp] = '\0';
              pb_nojs_store_set_cookie_ex(cidx, top_host, u.host, tmpck,
                                          pol ? pol->cookie_max_days : 0);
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
