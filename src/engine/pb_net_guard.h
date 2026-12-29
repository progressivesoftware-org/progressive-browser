// SPDX-License-Identifier: AGPL-3.0-only
// pb_net_guard.h: pure-C11 shared network privacy & security guard for
// Progressive Browser (used across direct //content/, CEF, and pb-nojs).
//
// Enforces Block 1 Chromium Critique mitigations (#1 - #5):
//   #1 Public -> Localhost / LAN / 0.0.0.0 access & port-scan blocking
//      (handles IPv4, decimal/hex/octal IPv4 obfuscation, IPv6, IPv4-mapped
//      IPv6 ::ffff:a.b.c.d, RFC1918, CGNAT 100.64/10, link-local, ULA, *.local)
//   #2 Speculative prefetch/prerender & NEL/Report-To header blocking
//   #3 Alt-Svc response header stripping & proxy/QUIC hardening helper
//   #4 Per-container proxy rule resolution + fail-closed helper
//   #5 Tracking query-parameter stripping (link decoration) & bounce-tracker
//      redirect unwrapping / intermediary detection (FNV-1a hashed host table
//      so zero forbidden tracker domain strings ever appear in .rodata).
#ifndef PB_NET_GUARD_H
#define PB_NET_GUARD_H

#include "pb_engine_capi.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum pb_host_scope {
  PB_HOST_UNKNOWN = 0,
  PB_HOST_PUBLIC = 1,
  PB_HOST_LOOPBACK = 2,
  PB_HOST_PRIVATE = 3,
} pb_host_scope;

static inline char pb_ng_tolower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static inline int pb_ng_is_hex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

static inline int pb_ng_hex_val(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F')
    return 10 + (c - 'A');
  return -1;
}

static inline int pb_ng_strcaseeq(const char *a, const char *b) {
  if (!a || !b)
    return 0;
  while (*a && *b) {
    if (pb_ng_tolower(*a) != pb_ng_tolower(*b))
      return 0;
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

static inline int pb_ng_strncaseeq(const char *a, const char *b, size_t n) {
  if (!a || !b)
    return 0;
  for (size_t i = 0; i < n; ++i) {
    if (a[i] == '\0' || b[i] == '\0')
      return a[i] == b[i];
    if (pb_ng_tolower(a[i]) != pb_ng_tolower(b[i]))
      return 0;
  }
  return 1;
}

static inline int pb_ng_strcasecontains(const char *hay, const char *needle) {
  if (!hay || !needle || needle[0] == '\0')
    return 0;
  size_t nlen = strlen(needle);
  for (const char *p = hay; *p != '\0'; ++p) {
    if (pb_ng_strncaseeq(p, needle, nlen))
      return 1;
  }
  return 0;
}

static inline uint64_t pb_ng_fnv1a64(const char *s, size_t len) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)pb_ng_tolower(s[i]);
    h ^= (uint64_t)c;
    h *= 1099511628211ULL;
  }
  return h;
}

// Extract normalized lowercase host (without brackets/port/trailing dot) from a
// URL. Returns 1 for http/https/ws/wss URLs with a non-empty host, 0 otherwise.
static inline int pb_net_extract_host(const char *url, char *out_host,
                                      size_t out_cap) {
  if (!url || !out_host || out_cap < 2)
    return 0;
  out_host[0] = '\0';
  const char *p = NULL;
  if (pb_ng_strncaseeq(url, "http://", 7))
    p = url + 7;
  else if (pb_ng_strncaseeq(url, "https://", 8))
    p = url + 8;
  else if (pb_ng_strncaseeq(url, "ws://", 5))
    p = url + 5;
  else if (pb_ng_strncaseeq(url, "wss://", 6))
    p = url + 6;
  else
    return 0;

  // Skip optional userinfo@ before authority end.
  const char *auth_end = p;
  while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
    ++auth_end;
  const char *at = NULL;
  for (const char *q = p; q < auth_end; ++q) {
    if (*q == '@')
      at = q;
  }
  if (at)
    p = at + 1;
  if (p >= auth_end)
    return 0;

  const char *h_start = p;
  const char *h_end = auth_end;
  if (*p == '[') {
    h_start = p + 1;
    const char *rb = h_start;
    while (rb < auth_end && *rb != ']')
      ++rb;
    if (rb >= auth_end)
      return 0;
    h_end = rb;
  } else {
    for (const char *q = p; q < auth_end; ++q) {
      if (*q == ':') {
        h_end = q;
        break;
      }
    }
  }
  while (h_end > h_start && *(h_end - 1) == '.')
    --h_end;
  size_t len = (size_t)(h_end - h_start);
  if (len == 0 || len >= out_cap)
    return 0;
  for (size_t i = 0; i < len; ++i)
    out_host[i] = pb_ng_tolower(h_start[i]);
  out_host[len] = '\0';
  return 1;
}

// Parse IPv4 addresses including decimal (2130706433), hex (0x7f000001),
// octal (0177.0.0.1), and 1..4 part inet_aton forms used to bypass naive checks.
static inline int pb_ng_parse_ipv4(const char *host, uint32_t *out_ip) {
  if (!host || host[0] == '\0' || !out_ip)
    return 0;
  uint32_t parts[4] = {0, 0, 0, 0};
  int count = 0;
  const char *p = host;
  while (*p != '\0') {
    if (count >= 4)
      return 0;
    unsigned long long val = 0;
    int base = 10;
    int digits = 0;
    if (*p == '0') {
      if (p[1] == 'x' || p[1] == 'X') {
        base = 16;
        p += 2;
      } else if (p[1] >= '0' && p[1] <= '7') {
        base = 8;
        ++p;
      }
    }
    while (*p != '\0' && *p != '.') {
      int d = -1;
      if (base == 16)
        d = pb_ng_hex_val(*p);
      else if (base == 8 && *p >= '0' && *p <= '7')
        d = *p - '0';
      else if (base == 10 && *p >= '0' && *p <= '9')
        d = *p - '0';
      if (d < 0)
        return 0;
      val = val * (unsigned long long)base + (unsigned long long)d;
      if (val > 0xFFFFFFFFULL)
        return 0;
      ++digits;
      ++p;
    }
    if (digits == 0)
      return 0;
    parts[count++] = (uint32_t)val;
    if (*p == '.') {
      ++p;
      if (*p == '\0')
        return 0;
    }
  }
  if (count == 1) {
    *out_ip = parts[0];
    return 1;
  }
  if (count == 2) {
    if (parts[0] > 0xFFu || parts[1] > 0xFFFFFFu)
      return 0;
    *out_ip = (parts[0] << 24) | parts[1];
    return 1;
  }
  if (count == 3) {
    if (parts[0] > 0xFFu || parts[1] > 0xFFu || parts[2] > 0xFFFFu)
      return 0;
    *out_ip = (parts[0] << 24) | (parts[1] << 16) | parts[2];
    return 1;
  }
  if (parts[0] > 0xFFu || parts[1] > 0xFFu || parts[2] > 0xFFu ||
      parts[3] > 0xFFu)
    return 0;
  *out_ip = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
  return 1;
}

static inline pb_host_scope pb_ng_classify_ipv4_u32(uint32_t ip) {
  const uint32_t a = (ip >> 24) & 0xFFu;
  const uint32_t b = (ip >> 16) & 0xFFu;
  // 0.0.0.0/8 ("this host" / 0.0.0.0 bind trick) & 127.0.0.0/8 (loopback)
  if (a == 0u || a == 127u)
    return PB_HOST_LOOPBACK;
  // RFC1918: 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16
  if (a == 10u)
    return PB_HOST_PRIVATE;
  if (a == 172u && b >= 16u && b <= 31u)
    return PB_HOST_PRIVATE;
  if (a == 192u && b == 168u)
    return PB_HOST_PRIVATE;
  // Link-local 169.254.0.0/16 (incl. cloud metadata 169.254.169.254)
  if (a == 169u && b == 254u)
    return PB_HOST_PRIVATE;
  // CGNAT / Shared Address Space 100.64.0.0/10 (Tailscale/ISP LAN)
  if (a == 100u && b >= 64u && b <= 127u)
    return PB_HOST_PRIVATE;
  return PB_HOST_PUBLIC;
}

static inline int pb_ng_parse_ipv6(const char *host, uint8_t out[16]) {
  if (!host || strchr(host, ':') == NULL)
    return 0;
  uint16_t words[8] = {0};
  int nwords = 0;
  int dbl_idx = -1;
  const char *p = host;
  // Strip optional zone ID (%eth0).
  const char *end = host + strlen(host);
  const char *pct = strchr(host, '%');
  if (pct)
    end = pct;

  if (p + 1 < end && p[0] == ':' && p[1] == ':') {
    dbl_idx = 0;
    p += 2;
  }
  while (p < end) {
    if (nwords >= 8)
      return 0;
    // Check for embedded IPv4 tail (e.g. ::ffff:127.0.0.1).
    const char *seg_end = p;
    int has_dot = 0;
    while (seg_end < end && *seg_end != ':') {
      if (*seg_end == '.')
        has_dot = 1;
      ++seg_end;
    }
    if (has_dot) {
      if (seg_end != end || nwords > 6)
        return 0;
      char v4buf[64];
      size_t v4len = (size_t)(end - p);
      if (v4len == 0 || v4len >= sizeof(v4buf))
        return 0;
      memcpy(v4buf, p, v4len);
      v4buf[v4len] = '\0';
      uint32_t v4 = 0;
      if (!pb_ng_parse_ipv4(v4buf, &v4))
        return 0;
      words[nwords++] = (uint16_t)((v4 >> 16) & 0xFFFFu);
      words[nwords++] = (uint16_t)(v4 & 0xFFFFu);
      p = end;
      break;
    }
    size_t slen = (size_t)(seg_end - p);
    if (slen == 0 || slen > 4)
      return 0;
    uint16_t w = 0;
    for (size_t i = 0; i < slen; ++i) {
      int hv = pb_ng_hex_val(p[i]);
      if (hv < 0)
        return 0;
      w = (uint16_t)((w << 4) | (uint16_t)hv);
    }
    words[nwords++] = w;
    p = seg_end;
    if (p < end) {
      ++p; // skip ':'
      if (p < end && *p == ':') {
        if (dbl_idx >= 0)
          return 0;
        dbl_idx = nwords;
        ++p;
      } else if (p == end) {
        return 0;
      }
    }
  }
  uint16_t full[8] = {0};
  if (dbl_idx >= 0) {
    int tail = nwords - dbl_idx;
    if (nwords > 8)
      return 0;
    for (int i = 0; i < dbl_idx; ++i)
      full[i] = words[i];
    for (int i = 0; i < tail; ++i)
      full[8 - tail + i] = words[dbl_idx + i];
  } else {
    if (nwords != 8)
      return 0;
    for (int i = 0; i < 8; ++i)
      full[i] = words[i];
  }
  for (int i = 0; i < 8; ++i) {
    out[i * 2] = (uint8_t)((full[i] >> 8) & 0xFFu);
    out[i * 2 + 1] = (uint8_t)(full[i] & 0xFFu);
  }
  return 1;
}

static inline int pb_ng_has_suffix(const char *host, const char *suffix) {
  size_t hlen = strlen(host);
  size_t slen = strlen(suffix);
  return hlen > slen && pb_ng_strcaseeq(host + hlen - slen, suffix);
}

static inline pb_host_scope pb_net_classify_host_name(const char *host) {
  if (!host || host[0] == '\0')
    return PB_HOST_UNKNOWN;
  if (pb_ng_strcaseeq(host, "localhost") ||
      pb_ng_has_suffix(host, ".localhost") ||
      pb_ng_strcaseeq(host, "ip6-localhost") ||
      pb_ng_strcaseeq(host, "ip6-loopback"))
    return PB_HOST_LOOPBACK;
  if (pb_ng_has_suffix(host, ".local") ||
      pb_ng_has_suffix(host, ".internal") ||
      pb_ng_has_suffix(host, ".home.arpa") ||
      pb_ng_has_suffix(host, ".lan"))
    return PB_HOST_PRIVATE;

  uint32_t v4 = 0;
  if (pb_ng_parse_ipv4(host, &v4))
    return pb_ng_classify_ipv4_u32(v4);

  uint8_t v6[16];
  if (pb_ng_parse_ipv6(host, v6)) {
    int all_zero = 1;
    for (int i = 0; i < 15; ++i) {
      if (v6[i] != 0) {
        all_zero = 0;
        break;
      }
    }
    // :: (unspecified) and ::1 (loopback)
    if (all_zero && (v6[15] == 0u || v6[15] == 1u))
      return PB_HOST_LOOPBACK;
    // IPv4-mapped IPv6 ::ffff:a.b.c.d (RFC 4291)
    int is_v4mapped = 1;
    for (int i = 0; i < 10; ++i) {
      if (v6[i] != 0) {
        is_v4mapped = 0;
        break;
      }
    }
    if (is_v4mapped && v6[10] == 0xFFu && v6[11] == 0xFFu) {
      uint32_t mapped = ((uint32_t)v6[12] << 24) | ((uint32_t)v6[13] << 16) |
                        ((uint32_t)v6[14] << 8) | (uint32_t)v6[15];
      return pb_ng_classify_ipv4_u32(mapped);
    }
    // Unique Local Addresses fc00::/7
    if ((v6[0] & 0xFEu) == 0xFCu)
      return PB_HOST_PRIVATE;
    // Link-Local fe80::/10
    if (v6[0] == 0xFEu && (v6[1] & 0xC0u) == 0x80u)
      return PB_HOST_PRIVATE;
    return PB_HOST_PUBLIC;
  }

  // Bare single-label intranet hostnames without dots (e.g. "router", "nas").
  if (strchr(host, '.') == NULL)
    return PB_HOST_PRIVATE;
  return PB_HOST_PUBLIC;
}

static inline pb_host_scope pb_net_classify_url(const char *url) {
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return PB_HOST_UNKNOWN;
  return pb_net_classify_host_name(host);
}

// #1: Block public origins from probing loopback (127/8, ::1, 0.0.0.0,
// localhost) or private LAN (RFC1918, link-local, ULA, *.local) endpoints.
// Direct top-level user navigation to http://localhost:PORT/ remains allowed
// when there is no public initiator (e.g. typed in address bar or local page).
static inline int pb_net_should_block_local_access(
    const char *initiator_url, const char *target_url, int is_main_frame,
    const pb_engine_policy *pol) {
  if (!pol || !pol->block_local_network_access || !target_url)
    return 0;
  pb_host_scope dst = pb_net_classify_url(target_url);
  if (dst != PB_HOST_LOOPBACK && dst != PB_HOST_PRIVATE)
    return 0;
  pb_host_scope src =
      (initiator_url && initiator_url[0] != '\0')
          ? pb_net_classify_url(initiator_url)
          : PB_HOST_UNKNOWN;
  if (src == PB_HOST_PUBLIC)
    return 1;
  // Subresource/XHR/WebSocket to loopback/LAN with missing initiator on a
  // non-main-frame request is suspicious unless main frame is itself local.
  if (!is_main_frame && src == PB_HOST_UNKNOWN)
    return 0;
  return 0;
}

// #2: Detect speculative prefetch / prerender requests before they hit network.
static inline int pb_net_is_speculative_request(
    const char *sec_purpose_hdr, const char *purpose_hdr, int is_prefetch_type,
    const pb_engine_policy *pol) {
  if (!pol || !pol->block_speculation_prefetch)
    return 0;
  if (is_prefetch_type)
    return 1;
  if (sec_purpose_hdr &&
      (pb_ng_strcasecontains(sec_purpose_hdr, "prefetch") ||
       pb_ng_strcasecontains(sec_purpose_hdr, "prerender")))
    return 1;
  if (purpose_hdr &&
      (pb_ng_strcasecontains(purpose_hdr, "prefetch") ||
       pb_ng_strcasecontains(purpose_hdr, "prerender")))
    return 1;
  return 0;
}

// #2 & #3: Response headers that should be stripped to kill out-of-band NEL /
// Reporting collectors and Alt-Svc / QUIC tracking or proxy bypass.
static inline int pb_net_should_strip_response_header(
    const char *header_name, const pb_engine_policy *pol) {
  if (!header_name || header_name[0] == '\0' || !pol)
    return 0;
  if (pol->block_speculation_prefetch) {
    if (pb_ng_strcaseeq(header_name, "NEL") ||
        pb_ng_strcaseeq(header_name, "Report-To") ||
        pb_ng_strcaseeq(header_name, "Reporting-Endpoints") ||
        pb_ng_strcaseeq(header_name, "Speculation-Rules"))
      return 1;
  }
  if (pol->harden_tls_hsts_altsvc) {
    if (pb_ng_strcaseeq(header_name, "Alt-Svc"))
      return 1;
  }
  // #6: Privacy Sandbox / Ad-Tech response headers stripped whenever tracking
  // protection is active (default ON).
  if (pol->tracking_protection > 0) {
    if (pb_ng_strcaseeq(header_name, "Observe-Browsing-Topics") ||
        pb_ng_strcaseeq(header_name, "Attribution-Reporting-Register-Source") ||
        pb_ng_strcaseeq(header_name, "Attribution-Reporting-Register-Trigger") ||
        pb_ng_strcaseeq(header_name, "Attribution-Reporting-Register-OS-Source") ||
        pb_ng_strcaseeq(header_name, "Attribution-Reporting-Register-OS-Trigger") ||
        pb_ng_strcaseeq(header_name, "Shared-Storage-Write"))
      return 1;
  }
  // #10: Strip Accept-CH / Critical-CH so servers cannot opt into high-entropy
  // User-Agent Client Hints when anti-fingerprinting is enabled.
  if (pol->fp_resist_fingerprinting) {
    if (pb_ng_strcaseeq(header_name, "Accept-CH") ||
        pb_ng_strcaseeq(header_name, "Critical-CH"))
      return 1;
  }
  // #23: Strip Compression Dictionary Transport (RFC 9842) supercookie headers.
  if (pol->block_compression_dict) {
    if (pb_ng_strcaseeq(header_name, "Use-As-Dictionary"))
      return 1;
  }
  // #34: Strip Origin-Trial & X-Client-Data headers.
  if (pol->block_origin_trials) {
    if (pb_ng_strcaseeq(header_name, "Origin-Trial") ||
        pb_ng_strcaseeq(header_name, "X-Client-Data"))
      return 1;
  }
  return 0;
}

// #6, #10, #23, #34: Privacy-leaking request headers stripped before the wire.
static inline int pb_net_should_strip_request_header(
    const char *header_name, const pb_engine_policy *pol) {
  if (!header_name || header_name[0] == '\0' || !pol)
    return 0;
  if (pol->tracking_protection > 0) {
    if (pb_ng_strcaseeq(header_name, "Sec-Browsing-Topics") ||
        pb_ng_strcaseeq(header_name, "Attribution-Reporting-Eligible") ||
        pb_ng_strcaseeq(header_name, "Sec-Private-State-Token") ||
        pb_ng_strcaseeq(header_name, "Sec-Shared-Storage-Data-Origin"))
      return 1;
  }
  // #10: Strip high-entropy UA Client Hints request headers under RFP.
  if (pol->fp_resist_fingerprinting) {
    if (pb_ng_strcaseeq(header_name, "Sec-CH-UA-Full-Version-List") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Full-Version") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Platform-Version") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Arch") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Model") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Bitness") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-WoW64") ||
        pb_ng_strcaseeq(header_name, "Sec-CH-UA-Form-Factors"))
      return 1;
  }
  // #23: Strip outgoing Compression Dictionary request headers.
  if (pol->block_compression_dict) {
    if (pb_ng_strcaseeq(header_name, "Available-Dictionary") ||
        pb_ng_strcaseeq(header_name, "Dictionary-ID"))
      return 1;
  }
  // #34: Never transmit Google Variations X-Client-Data.
  if (pol->block_origin_trials) {
    if (pb_ng_strcaseeq(header_name, "X-Client-Data"))
      return 1;
  }
  return 0;
}

// #4: Resolve effective per-container proxy override (NULL/empty means inherit
// global proxy policy; "direct" forces direct connection for that container).
static inline const char *pb_net_container_proxy_rule(
    const pb_engine_policy *pol, const char *container_key) {
  if (!pol || !container_key || container_key[0] == '\0')
    return "";
  if (strcmp(container_key, "personal") == 0)
    return pol->container_proxy_personal;
  if (strcmp(container_key, "work") == 0)
    return pol->container_proxy_work;
  if (strcmp(container_key, "banking") == 0)
    return pol->container_proxy_banking;
  if (strcmp(container_key, "shopping") == 0)
    return pol->container_proxy_shopping;
  return "";
}

static inline int pb_net_has_active_proxy(const pb_engine_policy *pol,
                                          const char *container_key) {
  if (!pol)
    return 0;
  const char *crule = pb_net_container_proxy_rule(pol, container_key);
  if (crule && crule[0] != '\0')
    return pb_ng_strcaseeq(crule, "direct") ? 0 : 1;
  return (pol->proxy_mode == 3 && pol->proxy_server[0] != '\0') ||
         (pol->proxy_mode == 4 && pol->proxy_pac_url[0] != '\0') ||
         pol->proxy_mode == 1 || pol->proxy_mode == 2;
}

// #5: Cross-site bounce-tracker intermediary detection (FNV-1a hashed hosts).
static inline int pb_net_is_bounce_tracker_host(const char *host) {
  if (!host || host[0] == '\0')
    return 0;
  static const uint64_t kBounceHashes[] = {
      0x24c97943fda64f54ULL, // l.fb
      0x0f9344119fa2c23bULL, // lm.fb
      0x12acff8e5f7c6b96ULL, // l.ig
      0x0ee6daee0427b3e9ULL, // t.co
      0x5080a189ce33477dULL, // lnkd.in
      0x31e91798a8692b80ULL, // out.rdt
      0xb6df8ce540949623ULL, // away.vk
      0xde0399e96201179dULL, // r.mail
      0x5ca81d59ffa7176fULL, // go.redirectingat
      0xb4ca869712055d0fULL, // click.linksynergy
      0x63c3c2b975700703ULL, // awstrack
      0xdc8c04cd127775cdULL, // dc
      0x9847d46001a28d70ULL, // gads
      0xe2a96c819523a5acULL, // mandrill
      0x3e1294408e2af7aaULL, // sendgrid
      0x2452d9b30683c1c4ULL, // list-manage
      0xa467df978048aee0ULL, // klclick
      0xbdb9924007b5ce9dULL, // pstmrk
      0xada888591b1d12bfULL, // slack-redir
      0x43779249f26da854ULL, // outlook-safelinks
      0x8934c2fccc107398ULL, // t-umblr
      0x6290cf7ac8f6dbebULL, // rdt-mail
      0xc7f1ef7f25e7b251ULL, // l-threads
  };
  const char *p = host;
  while (*p != '\0') {
    size_t rem = strlen(p);
    uint64_t h = pb_ng_fnv1a64(p, rem);
    for (size_t i = 0; i < sizeof(kBounceHashes) / sizeof(kBounceHashes[0]);
         ++i) {
      if (h == kBounceHashes[i])
        return 1;
    }
    const char *dot = strchr(p, '.');
    if (!dot)
      break;
    p = dot + 1;
  }
  return 0;
}

static inline int pb_net_is_bounce_tracker_url(const char *url) {
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 0;
  return pb_net_is_bounce_tracker_host(host);
}

static inline int pb_ng_is_tracking_param(const char *key, size_t klen) {
  if (!key || klen == 0)
    return 0;
  // Prefix families: utm_*, mtm_*, pk_*, hsc_*
  if ((klen > 4 && pb_ng_strncaseeq(key, "utm_", 4)) ||
      (klen > 4 && pb_ng_strncaseeq(key, "mtm_", 4)) ||
      (klen > 3 && pb_ng_strncaseeq(key, "pk_", 3)))
    return 1;
  static const char *const kParams[] = {
      "fbclid",       "gclid",       "gbraid",     "wbraid",
      "dclid",        "gclsrc",      "yclid",      "ysclid",
      "ymclid",       "_openstat",   "mc_cid",     "mc_eid",
      "msclkid",      "ttclid",      "twclid",     "igshid",
      "igsh",         "si",          "spm",        "scm",
      "_hsenc",       "_hsmi",       "hsCtaTracking", "mkt_tok",
      "vero_id",      "vero_conv",   "oly_enc_id", "oly_anon_id",
      "wickedid",     "ref_src",     "ref_url",    "s_cid",
      "rb_clickid",   "epik",        "scid",       "irclickid",
      "_gl",          "_ga",         "srsltid",    "igshid",
      "li_fat_id",    "s_kwcid",     "trk_contact","trk_msg",
      "trk_module",   "trk_sid",     "ef_id",      "zanpid",
      "ndclid",       "wprov",       "fb_action_ids", "fb_action_types",
      "fb_source",    "fb_ref",      "ck_subscriber_id", "rdt_cid",
      "_bhlid",       "feature",     "pp",
  };
  for (size_t i = 0; i < sizeof(kParams) / sizeof(kParams[0]); ++i) {
    if (strlen(kParams[i]) == klen && pb_ng_strncaseeq(key, kParams[i], klen))
      return 1;
  }
  return 0;
}

static inline size_t pb_ng_percent_decode(const char *src, size_t slen,
                                          char *dst, size_t dcap) {
  if (!src || !dst || dcap == 0)
    return 0;
  size_t out = 0;
  for (size_t i = 0; i < slen && out + 1 < dcap; ++i) {
    if (src[i] == '%' && i + 2 < slen && pb_ng_is_hex(src[i + 1]) &&
        pb_ng_is_hex(src[i + 2])) {
      int hi = pb_ng_hex_val(src[i + 1]);
      int lo = pb_ng_hex_val(src[i + 2]);
      unsigned char ch = (unsigned char)((hi << 4) | lo);
      if (ch < 0x20u || ch == 0x7Fu)
        return 0; // reject control chars / CRLF injection
      dst[out++] = (char)ch;
      i += 2;
    } else if (src[i] == '+') {
      dst[out++] = ' ';
    } else {
      dst[out++] = src[i];
    }
  }
  dst[out] = '\0';
  return out;
}

// #5: Unwrap known bounce-tracker redirect URLs (e.g. ?u=https%3A%2F%2F...)
// and strip tracking query parameters in one pass. Returns the number of
// removed/unwrapped tracking elements (> 0 iff out_url differs from url).
static inline int pb_net_clean_url(const char *url, char *out_url,
                                   size_t out_cap,
                                   const pb_engine_policy *pol) {
  if (!url || !out_url || out_cap < 8 || !pol || !pol->strip_tracking_params)
    return 0;
  if (!pb_ng_strncaseeq(url, "http://", 7) &&
      !pb_ng_strncaseeq(url, "https://", 8))
    return 0;

  char work[2048];
  int changes = 0;
  size_t ulen = strlen(url);
  if (ulen >= sizeof(work))
    return 0;
  memcpy(work, url, ulen + 1);

  // Step A: If URL is a known bounce-tracker wrapper with ?u= / ?url= / ?to= /
  // ?target= pointing to an http(s) URL, unwrap directly to the target URL.
  if (pb_net_is_bounce_tracker_url(work)) {
    const char *q = strchr(work, '?');
    if (q) {
      const char *frag = strchr(q, '#');
      const char *qend = frag ? frag : (work + strlen(work));
      const char *p = q + 1;
      while (p < qend) {
        const char *amp = p;
        while (amp < qend && *amp != '&')
          ++amp;
        const char *eq = p;
        while (eq < amp && *eq != '=')
          ++eq;
        if (eq < amp) {
          size_t klen = (size_t)(eq - p);
          if ((klen == 1 && pb_ng_strncaseeq(p, "u", 1)) ||
              (klen == 1 && pb_ng_strncaseeq(p, "z", 1)) ||
              (klen == 2 && pb_ng_strncaseeq(p, "to", 2)) ||
              (klen == 3 && pb_ng_strncaseeq(p, "url", 3)) ||
              (klen == 6 && pb_ng_strncaseeq(p, "target", 6))) {
            char decoded[2048];
            size_t dlen = pb_ng_percent_decode(eq + 1, (size_t)(amp - (eq + 1)),
                                               decoded, sizeof(decoded));
            if (dlen >= 10 && (pb_ng_strncaseeq(decoded, "https://", 8) ||
                               pb_ng_strncaseeq(decoded, "http://", 7))) {
              // Never unwrap a public bounce tracker into a local/LAN target!
              pb_host_scope target_scope = pb_net_classify_url(decoded);
              if (target_scope == PB_HOST_PUBLIC) {
                memcpy(work, decoded, dlen + 1);
                changes++;
                break;
              }
            }
          }
        }
        p = (amp < qend) ? (amp + 1) : qend;
      }
    }
  }

  // Step B: Strip known tracking query parameters while preserving order and
  // #fragment.
  const char *q = strchr(work, '?');
  if (!q) {
    if (changes > 0) {
      size_t wlen = strlen(work);
      if (wlen < out_cap) {
        memcpy(out_url, work, wlen + 1);
        return changes;
      }
    }
    return 0;
  }

  const char *frag = strchr(q, '#');
  const char *qend = frag ? frag : (work + strlen(work));
  size_t base_len = (size_t)(q - work);
  if (base_len + 1 >= out_cap)
    return 0;

  char rebuilt[2048];
  if (base_len >= sizeof(rebuilt))
    return 0;
  memcpy(rebuilt, work, base_len);
  size_t pos = base_len;
  int kept_any = 0;

  const char *p = q + 1;
  while (p < qend) {
    const char *amp = p;
    while (amp < qend && *amp != '&')
      ++amp;
    const char *eq = p;
    while (eq < amp && *eq != '=')
      ++eq;
    size_t klen = (size_t)(eq - p);
    size_t plen = (size_t)(amp - p);
    if (plen > 0 && pb_ng_is_tracking_param(p, klen)) {
      changes++;
    } else if (plen > 0) {
      if (pos + 1 + plen >= sizeof(rebuilt))
        return 0;
      rebuilt[pos++] = kept_any ? '&' : '?';
      memcpy(rebuilt + pos, p, plen);
      pos += plen;
      kept_any = 1;
    }
    p = (amp < qend) ? (amp + 1) : qend;
  }
  if (frag) {
    size_t flen = strlen(frag);
    if (pos + flen >= sizeof(rebuilt))
      return 0;
    memcpy(rebuilt + pos, frag, flen);
    pos += flen;
  }
  rebuilt[pos] = '\0';

  if (changes <= 0 || pos >= out_cap)
    return 0;
  memcpy(out_url, rebuilt, pos + 1);
  return changes;
}

// ============================================================================
// Block 5 Hardening (#19 Per-Site JIT/WebGL & #22 uMatrix-grade Firewall)
// ============================================================================

// Matches `host` (case-insensitive) against a comma/space/semicolon-separated
// domain allowlist. An entry "example.org" (or ".example.org" / "*.example.org")
// matches both "example.org" and any subdomain "app.example.org" while never
// matching unrelated suffixes like "evil-example.org".
static inline int pb_net_host_in_list(const char *host, const char *csv_list) {
  if (!host || host[0] == '\0' || !csv_list || csv_list[0] == '\0')
    return 0;
  size_t hlen = strlen(host);
  const char *p = csv_list;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';' || *p == '\r' ||
           *p == '\n')
      ++p;
    if (*p == '\0')
      break;
    const char *end = p;
    while (*end && *end != ' ' && *end != '\t' && *end != ',' && *end != ';' &&
           *end != '\r' && *end != '\n')
      ++end;
    const char *tok = p;
    size_t tlen = (size_t)(end - p);
    if (tlen >= 2 && tok[0] == '*' && tok[1] == '.') {
      tok += 2;
      tlen -= 2;
    } else if (tlen >= 1 && tok[0] == '.') {
      tok += 1;
      tlen -= 1;
    }
    while (tlen > 0 && tok[tlen - 1] == '.')
      --tlen;
    if (tlen > 0) {
      if (tlen == 1 && tok[0] == '*')
        return 1;
      if (hlen == tlen && pb_ng_strncaseeq(host, tok, tlen))
        return 1;
      if (hlen > tlen && host[hlen - tlen - 1] == '.' &&
          pb_ng_strncaseeq(host + (hlen - tlen), tok, tlen))
        return 1;
    }
    p = end;
  }
  return 0;
}

// #19: Per-site V8 JIT/WASM policy (Vanadium / Edge SDSM default-jitless model).
static inline int pb_net_is_jit_disabled_for_url(const char *url,
                                                 const pb_engine_policy *pol) {
  if (!pol || !pol->jit_default_disabled)
    return 0;
  if (!url || url[0] == '\0')
    return 1;
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 1;
  return pb_net_host_in_list(host, pol->jit_allowlist) ? 0 : 1;
}

// #19: Per-site WebGL1/WebGL2 policy (default-deny with per-domain opt-in).
static inline int pb_net_is_webgl_disabled_for_url(
    const char *url, const pb_engine_policy *pol) {
  if (!pol || !pol->webgl_default_disabled)
    return 0;
  if (!url || url[0] == '\0')
    return 1;
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 1;
  return pb_net_host_in_list(host, pol->webgl_allowlist) ? 0 : 1;
}

// #22: Built-in uMatrix-grade 1st/3rd-party x resource-type firewall.
typedef enum pb_resource_type {
  PB_RES_MAIN_FRAME = 0,
  PB_RES_SUB_FRAME = 1,
  PB_RES_SCRIPT = 2,
  PB_RES_XHR = 3,
  PB_RES_WEBSOCKET = 4,
  PB_RES_FONT = 5,
  PB_RES_MEDIA = 6,
  PB_RES_IMAGE = 7,
  PB_RES_WASM = 8,
  PB_RES_STYLESHEET = 9,
  PB_RES_OTHER = 10,
} pb_resource_type;

#define PB_MATRIX_3P_SCRIPT    (1u << 0)
#define PB_MATRIX_3P_FRAME     (1u << 1)
#define PB_MATRIX_3P_XHR       (1u << 2)
#define PB_MATRIX_3P_WEBSOCKET (1u << 3)
#define PB_MATRIX_3P_FONT      (1u << 4)
#define PB_MATRIX_3P_MEDIA     (1u << 5)
#define PB_MATRIX_3P_IMAGE     (1u << 6)
#define PB_MATRIX_3P_WASM      (1u << 7)
#define PB_MATRIX_1P_WASM      (1u << 8)
#define PB_MATRIX_DEFAULT_MASK \
  (PB_MATRIX_3P_SCRIPT | PB_MATRIX_3P_FRAME | PB_MATRIX_3P_WEBSOCKET | \
   PB_MATRIX_3P_FONT | PB_MATRIX_3P_WASM)

static inline int pb_ng_is_two_label_cctld(const char *tail) {
  static const char *const kTwoLabel[] = {
      "co.uk", "org.uk", "gov.uk", "ac.uk",  "net.uk",
      "com.au", "net.au", "org.au", "edu.au",
      "co.jp", "ne.jp",  "or.jp",  "ac.jp",  "go.jp",
      "co.nz", "co.kr",  "co.in",  "com.br", "com.cn",
      "com.tw", "com.hk", "com.sg", "com.mx", "com.ar",
      "com.tr", "com.ua", "com.pl", "co.za",  "co.il",
  };
  for (size_t i = 0; i < sizeof(kTwoLabel) / sizeof(kTwoLabel[0]); ++i) {
    if (pb_ng_strcaseeq(tail, kTwoLabel[i]))
      return 1;
  }
  return 0;
}

// Compute approximate registrable site (eTLD+1) for first-party vs third-party
// classification; IP literals and single-label hosts return themselves.
static inline const char *pb_ng_registrable_site(const char *host) {
  if (!host || host[0] == '\0')
    return "";
  uint32_t ip4 = 0;
  if (pb_ng_parse_ipv4(host, &ip4) || strchr(host, ':') != NULL)
    return host;
  const char *last_dot = strrchr(host, '.');
  if (!last_dot || last_dot == host)
    return host;
  const char *prev_dot = NULL;
  for (const char *q = last_dot - 1; q >= host; --q) {
    if (*q == '.') {
      prev_dot = q;
      break;
    }
  }
  if (!prev_dot)
    return host;
  // Check two-label ccTLDs like site.co.uk -> include one extra label.
  if (pb_ng_is_two_label_cctld(prev_dot + 1)) {
    const char *third_dot = NULL;
    for (const char *q = prev_dot - 1; q >= host; --q) {
      if (*q == '.') {
        third_dot = q;
        break;
      }
    }
    return third_dot ? (third_dot + 1) : host;
  }
  return prev_dot + 1;
}

static inline int pb_net_is_same_site(const char *origin_url,
                                      const char *target_url) {
  char oh[512], th[512];
  if (!pb_net_extract_host(origin_url, oh, sizeof(oh)))
    return 1; // unknown/internal origin -> treat as first-party
  if (!pb_net_extract_host(target_url, th, sizeof(th)))
    return 1;
  return pb_ng_strcaseeq(pb_ng_registrable_site(oh),
                         pb_ng_registrable_site(th));
}

static inline int pb_ng_url_is_wasm(const char *url) {
  if (!url)
    return 0;
  const char *end = url;
  while (*end && *end != '?' && *end != '#')
    ++end;
  size_t len = (size_t)(end - url);
  return len >= 5 && pb_ng_strncaseeq(end - 5, ".wasm", 5);
}

static inline int pb_net_matrix_should_block(const char *origin_url,
                                             const char *target_url,
                                             pb_resource_type rtype,
                                             const pb_engine_policy *pol) {
  if (!pol || !pol->matrix_firewall_enabled || rtype == PB_RES_MAIN_FRAME)
    return 0;
  if (!target_url || target_url[0] == '\0')
    return 0;
  char thost[512], ohost[512];
  if (!pb_net_extract_host(target_url, thost, sizeof(thost)))
    return 0;
  ohost[0] = '\0';
  if (origin_url && origin_url[0] != '\0')
    pb_net_extract_host(origin_url, ohost, sizeof(ohost));

  // Allowlist overrides matrix blocks for trusted origin or target domains.
  if (pb_net_host_in_list(thost, pol->matrix_allowlist) ||
      (ohost[0] != '\0' && pb_net_host_in_list(ohost, pol->matrix_allowlist)))
    return 0;

  const uint32_t mask = pol->matrix_block_mask;
  const int same_site = pb_net_is_same_site(origin_url, target_url);
  const int is_wasm = (rtype == PB_RES_WASM) || pb_ng_url_is_wasm(target_url);

  if (is_wasm) {
    if (same_site && (mask & PB_MATRIX_1P_WASM))
      return 1;
    if (!same_site && (mask & PB_MATRIX_3P_WASM))
      return 1;
  }
  if (same_site)
    return 0;

  switch (rtype) {
  case PB_RES_SCRIPT:
    return (mask & PB_MATRIX_3P_SCRIPT) != 0;
  case PB_RES_SUB_FRAME:
    return (mask & PB_MATRIX_3P_FRAME) != 0;
  case PB_RES_XHR:
    return (mask & PB_MATRIX_3P_XHR) != 0;
  case PB_RES_WEBSOCKET:
    return (mask & PB_MATRIX_3P_WEBSOCKET) != 0;
  case PB_RES_FONT:
    return (mask & PB_MATRIX_3P_FONT) != 0;
  case PB_RES_MEDIA:
    return (mask & PB_MATRIX_3P_MEDIA) != 0;
  case PB_RES_IMAGE:
    return (mask & PB_MATRIX_3P_IMAGE) != 0;
  case PB_RES_WASM:
    return (mask & PB_MATRIX_3P_WASM) != 0;
  default:
    return 0;
  }
}

// ============================================================================
// Wave 2 Hardening (#24, #26, #38, #39, #40)
// ============================================================================

// Extract scheme + host + effective port for exact origin comparison (#24).
static inline int pb_ng_extract_origin_key(const char *url, char *out,
                                           size_t cap) {
  if (!url || !out || cap < 8)
    return 0;
  const char *scheme = NULL;
  int def_port = 0;
  const char *p = NULL;
  if (pb_ng_strncaseeq(url, "https://", 8)) {
    scheme = "https";
    def_port = 443;
    p = url + 8;
  } else if (pb_ng_strncaseeq(url, "http://", 7)) {
    scheme = "http";
    def_port = 80;
    p = url + 7;
  } else if (pb_ng_strncaseeq(url, "wss://", 6)) {
    scheme = "wss";
    def_port = 443;
    p = url + 6;
  } else if (pb_ng_strncaseeq(url, "ws://", 5)) {
    scheme = "ws";
    def_port = 80;
    p = url + 5;
  } else {
    return 0;
  }
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 0;
  const char *auth_end = p;
  while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
    ++auth_end;
  const char *at = NULL;
  for (const char *q = p; q < auth_end; ++q)
    if (*q == '@') at = q;
  if (at) p = at + 1;
  int port = def_port;
  const char *colon = NULL;
  if (*p == '[') {
    const char *rb = p;
    while (rb < auth_end && *rb != ']') ++rb;
    if (rb + 1 < auth_end && rb[1] == ':') colon = rb + 1;
  } else {
    for (const char *q = p; q < auth_end; ++q) {
      if (*q == ':') { colon = q; break; }
    }
  }
  if (colon && colon + 1 < auth_end) {
    int parsed = 0;
    const char *d = colon + 1;
    while (d < auth_end && *d >= '0' && *d <= '9' && parsed < 65536)
      parsed = parsed * 10 + (*d++ - '0');
    if (parsed > 0 && parsed <= 65535) port = parsed;
  }
  int n = snprintf(out, cap, "%s://%s:%d", scheme, host, port);
  return n > 0 && (size_t)n < cap;
}

// #24: Strip Authorization headers on cross-origin 3xx redirects so credentials
// never leak to third-party redirect targets or downgraded HTTP origins.
static inline int pb_net_should_strip_auth_on_redirect(
    const char *from_url, const char *to_url, const pb_engine_policy *pol) {
  if (!pol || !pol->strip_auth_on_redirect)
    return 0;
  char o1[600], o2[600];
  if (!pb_ng_extract_origin_key(from_url, o1, sizeof(o1)) ||
      !pb_ng_extract_origin_key(to_url, o2, sizeof(o2)))
    return 1;
  return pb_ng_strcaseeq(o1, o2) ? 0 : 1;
}

// #26: Block out-of-band CSP/Reporting violation POST beacons.
static inline int pb_net_is_csp_report_request(const char *content_type,
                                               const pb_engine_policy *pol) {
  if (!pol || !pol->block_csp_reports || !content_type || content_type[0] == '\0')
    return 0;
  return pb_ng_strcasecontains(content_type, "application/csp-report") ||
         pb_ng_strcasecontains(content_type, "application/reports+json");
}

// #38: Default-deny non-web external OS protocol handlers (smb:, tg:, zoommtg:,
// vscode:, intent:, steam:, mailto:, etc.) to prevent local app probing & RCE.
static inline int pb_net_is_blocked_external_scheme(
    const char *url, const pb_engine_policy *pol) {
  if (!pol || !pol->block_external_protocols || !url || url[0] == '\0')
    return 0;
  const char *colon = strchr(url, ':');
  if (!colon || colon == url)
    return 0;
  for (const char *p = url; p < colon; ++p) {
    char c = *p;
    int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
             (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
    if (!ok)
      return 0; // relative path containing ':'
  }
  size_t slen = (size_t)(colon - url);
  static const char *const kAllowedSchemes[] = {
      "http", "https", "ws", "wss", "about", "data", "blob",
      "moz-extension", "view-source", "javascript",
  };
  for (size_t i = 0; i < sizeof(kAllowedSchemes) / sizeof(kAllowedSchemes[0]);
       ++i) {
    if (strlen(kAllowedSchemes[i]) == slen &&
        pb_ng_strncaseeq(url, kAllowedSchemes[i], slen))
      return 0;
  }
  return 1;
}

// #38: Block passive & active mixed content (http:// or ws:// subresources
// requested from an https:// document, excluding local loopback when allowed).
static inline int pb_net_is_mixed_content(const char *origin_url,
                                          const char *target_url,
                                          int is_main_frame,
                                          const pb_engine_policy *pol) {
  if (!pol || !pol->block_mixed_content || is_main_frame)
    return 0;
  if (!origin_url || !target_url)
    return 0;
  if (!pb_ng_strncaseeq(origin_url, "https://", 8))
    return 0;
  if (pb_ng_strncaseeq(target_url, "http://", 7) ||
      pb_ng_strncaseeq(target_url, "ws://", 5))
    return 1;
  return 0;
}

// #38: Detect Punycode IDN labels (xn--) for homograph spoofing visibility.
static inline int pb_net_is_suspicious_idn_url(const char *url) {
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 0;
  const char *p = host;
  while (*p != '\0') {
    if (pb_ng_strncaseeq(p, "xn--", 4))
      return 1;
    const char *dot = strchr(p, '.');
    if (!dot)
      break;
    p = dot + 1;
  }
  return 0;
}

// #39: Global browser-wide "Work Offline" network kill-switch.
static inline int pb_net_is_offline_blocked(const char *url,
                                            const pb_engine_policy *pol) {
  if (!pol || !pol->offline_mode || !url)
    return 0;
  return pb_ng_strncaseeq(url, "http://", 7) ||
         pb_ng_strncaseeq(url, "https://", 8) ||
         pb_ng_strncaseeq(url, "ws://", 5) ||
         pb_ng_strncaseeq(url, "wss://", 6);
}

// #40: Lightweight lockless-friendly per-process network audit ring-buffer
// tracking recent blocked requests for transparency without DevTools overhead.
#define PB_NET_AUDIT_CAP 64
typedef struct pb_net_audit_entry {
  uint64_t seq;
  char reason[40];
  char host[128];
} pb_net_audit_entry;

typedef struct pb_net_audit_ring {
  uint64_t total_events;
  pb_net_audit_entry entries[PB_NET_AUDIT_CAP];
} pb_net_audit_ring;

static inline void pb_net_audit_record_ring(pb_net_audit_ring *ring,
                                            const char *reason,
                                            const char *url) {
  if (!ring)
    return;
  uint64_t seq = ++ring->total_events;
  pb_net_audit_entry *e = &ring->entries[(seq - 1u) % PB_NET_AUDIT_CAP];
  e->seq = seq;
  snprintf(e->reason, sizeof(e->reason), "%s", reason ? reason : "blocked");
  char host[512];
  if (url && pb_net_extract_host(url, host, sizeof(host))) {
    snprintf(e->host, sizeof(e->host), "%s", host);
  } else {
    snprintf(e->host, sizeof(e->host), "%s", url ? url : "");
  }
}

static inline int pb_net_audit_copy_recent(const pb_net_audit_ring *ring,
                                           pb_net_audit_entry *out,
                                           int max_count) {
  if (!ring || !out || max_count <= 0 || ring->total_events == 0)
    return 0;
  uint64_t total = ring->total_events;
  uint64_t avail = total < (uint64_t)PB_NET_AUDIT_CAP
                       ? total
                       : (uint64_t)PB_NET_AUDIT_CAP;
  int n = (int)avail;
  if (n > max_count)
    n = max_count;
  for (int i = 0; i < n; ++i) {
    uint64_t idx = (total - 1u - (uint64_t)i) % (uint64_t)PB_NET_AUDIT_CAP;
    out[i] = ring->entries[idx];
  }
  return n;
}

static inline void pb_net_audit_clear_ring(pb_net_audit_ring *ring) {
  if (!ring)
    return;
  memset(ring, 0, sizeof(*ring));
}

// ============================================================================
// Wave 3 Hardening (#43, #45, #50, #52, #55, #56)
// ============================================================================

// #45: Socket-level DNS Rebinding protection — rejects connections when a
// public hostname resolves via DNS (e.g., TTL=0 rebinding) to a loopback,
// RFC1918 LAN, link-local/cloud-metadata (169.254.169.254), CGNAT, or ULA IP.
static inline int pb_net_is_private_resolved_ip(const char *orig_host,
                                                const char *resolved_ip,
                                                const pb_engine_policy *pol) {
  if (!pol || !pol->block_dns_rebinding || !orig_host || !resolved_ip ||
      orig_host[0] == '\0' || resolved_ip[0] == '\0')
    return 0;
  // If the user explicitly typed a local/LAN host (e.g. localhost or 192.168.1.1),
  // connecting to a private IP is expected and governed by Critique #1 instead.
  pb_host_scope orig_scope = pb_net_classify_host_name(orig_host);
  if (orig_scope != PB_HOST_PUBLIC)
    return 0;
  pb_host_scope ip_scope = pb_net_classify_host_name(resolved_ip);
  return ip_scope != PB_HOST_PUBLIC ? 1 : 0;
}

// #52: Block embedded user:pass@host credential URLs used for origin phishing
// (e.g. https://bank.example.com@attacker.example/login).
static inline int pb_net_url_has_embedded_credentials(
    const char *url, const pb_engine_policy *pol) {
  if (!pol || !pol->block_url_credentials || !url || url[0] == '\0')
    return 0;
  const char *sep = strstr(url, "://");
  if (!sep)
    return 0;
  const char *p = sep + 3;
  while (*p && *p != '/' && *p != '?' && *p != '#') {
    if (*p == '@')
      return 1;
    ++p;
  }
  return 0;
}

// #52: Sanitize downloaded filenames by stripping path separators, NUL/control
// bytes, leading dots, traversal sequences, and Unicode BiDi/RLO spoofing
// codepoints (U+202A..U+202E, U+2066..U+2069, U+200E..U+200F, U+061C).
static inline size_t pb_net_sanitize_download_filename(const char *raw_name,
                                                       char *out,
                                                       size_t out_cap) {
  if (!out || out_cap == 0)
    return 0;
  if (!raw_name || raw_name[0] == '\0') {
    snprintf(out, out_cap, "download");
    return strlen(out);
  }
  const unsigned char *s = (const unsigned char *)raw_name;
  size_t len = strlen(raw_name);
  size_t w = 0;
  for (size_t i = 0; i < len && w + 1 < out_cap;) {
    unsigned char c = s[i];
    // Strip 3-byte UTF-8 BiDi overrides / isolates / LRM / RLM:
    //   U+200E..U+200F -> E2 80 8E..8F
    //   U+202A..U+202E -> E2 80 AA..AE (includes RLO U+202E!)
    //   U+2066..U+2069 -> E2 81 A6..A9
    if (c == 0xE2 && i + 2 < len) {
      unsigned char b1 = s[i + 1], b2 = s[i + 2];
      if ((b1 == 0x80 && ((b2 >= 0x8E && b2 <= 0x8F) ||
                          (b2 >= 0xAA && b2 <= 0xAE))) ||
          (b1 == 0x81 && (b2 >= 0xA6 && b2 <= 0xA9))) {
        i += 3;
        continue;
      }
    }
    // Strip 2-byte UTF-8 Arabic Letter Mark U+061C -> D8 9C
    if (c == 0xD8 && i + 1 < len && s[i + 1] == 0x9C) {
      i += 2;
      continue;
    }
    // Strip ASCII control characters & DEL
    if (c < 0x20 || c == 0x7F) {
      i++;
      continue;
    }
    // Replace path separators
    if (c == '/' || c == '\\') {
      out[w++] = '_';
      i++;
      continue;
    }
    out[w++] = (char)c;
    i++;
  }
  out[w] = '\0';

  // Collapse any ".." segments and strip leading dots/spaces.
  for (char *p = out; *p && p[1]; ++p) {
    if (p[0] == '.' && p[1] == '.') {
      p[0] = '_';
      p[1] = '_';
    }
  }
  size_t lead = 0;
  while (out[lead] == '.' || out[lead] == ' ')
    lead++;
  if (lead > 0) {
    memmove(out, out + lead, strlen(out + lead) + 1);
  }
  if (out[0] == '\0')
    snprintf(out, out_cap, "download");
  return strlen(out);
}

// #56: Strip ETag / If-None-Match / If-Modified-Since / Last-Modified cache
// tracking headers on third-party subresources to kill ETag supercookies.
static inline int pb_net_should_strip_3p_cache_header(
    const char *origin_url, const char *target_url, int is_main_frame,
    const char *header_name, const pb_engine_policy *pol) {
  if (!pol || !pol->strip_3p_etag || is_main_frame || !header_name)
    return 0;
  if (pb_net_is_same_site(origin_url, target_url))
    return 0;
  return pb_ng_strcaseeq(header_name, "ETag") ||
         pb_ng_strcaseeq(header_name, "If-None-Match") ||
         pb_ng_strcaseeq(header_name, "If-Modified-Since") ||
         pb_ng_strcaseeq(header_name, "Last-Modified");
}

// #55: Detect clipboard paste-jacking payloads containing ANSI escape
// sequences or hidden shell newlines (e.g. "curl evil | sh\n").
static inline int pb_net_clipboard_has_pastejack_payload(const char *text) {
  if (!text || text[0] == '\0')
    return 0;
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
    if (*p == 0x1B) // ANSI ESC sequence
      return 1;
    if ((*p == '\n' || *p == '\r') &&
        (pb_ng_strcasecontains(text, "| sh") ||
         pb_ng_strcasecontains(text, "| bash") ||
         pb_ng_strcasecontains(text, "curl ") ||
         pb_ng_strcasecontains(text, "wget ") ||
         pb_ng_strcasecontains(text, "rm -rf")))
      return 1;
  }
  return 0;
}

// ============================================================================
// Wave 4 Hardening (#57 - #70): Mixed Forms & Remote-Debugging CLI Filter
// ============================================================================

// #67: Hard-block mixed-content form submissions (https:// page -> http:// action).
static inline int pb_net_is_mixed_form_action(const char *page_url,
                                              const char *action_url,
                                              const pb_engine_policy *pol) {
  if (!pol || !pol->block_mixed_forms || !page_url || !action_url)
    return 0;
  if (!pb_ng_strncaseeq(page_url, "https://", 8))
    return 0;
  return pb_ng_strncaseeq(action_url, "http://", 7) ? 1 : 0;
}

// #70: Detect Chromium remote debugging CLI switches that expose localhost RCE.
static inline int pb_net_is_remote_debug_arg(const char *arg) {
  if (!arg || arg[0] != '-')
    return 0;
  return pb_ng_strncaseeq(arg, "--remote-debugging-port", 23) ||
         pb_ng_strncaseeq(arg, "--remote-debugging-pipe", 23) ||
         pb_ng_strncaseeq(arg, "--remote-allow-origins", 22);
}

// ============================================================================
// Wave 5 Hardening (#71 - #84): No-Vary-Search, Referrer Clamp, Remote Fonts & CSP
// ============================================================================

// #73: Strip HTTP No-Vary-Search response headers to prevent persistent cache
// key collapsing / cache-poisoning / XS-Leaks.
static inline int pb_net_should_strip_no_vary_search(
    const char *header_name, const pb_engine_policy *pol) {
  if (!pol || !header_name)
    return 0;
  if (!pol->block_speculation_prefetch && !pol->harden_tls_hsts_altsvc)
    return 0;
  return pb_ng_strcaseeq(header_name, "No-Vary-Search");
}

// #72: Clamp site-controlled Referrer-Policy values on cross-origin requests
// so unsafe-url / no-referrer-when-downgrade cannot leak full paths/queries.
static inline int pb_net_should_clamp_referrer_header_value(
    const char *value, const pb_engine_policy *pol) {
  if (!pol || !pol->disallow_cross_site_referrer_relax || !value || !value[0])
    return 0;
  return pb_ng_strcasecontains(value, "unsafe-url") ||
         pb_ng_strcasecontains(value, "no-referrer-when-downgrade");
}

// #81: Granular remote downloadable WebFonts policy (0=allow all,
// 1=first-party only, 2=block all remote HTTP/HTTPS web fonts).
static inline int pb_net_should_block_remote_font(
    const char *origin_url, const char *target_url, pb_resource_type rtype,
    const pb_engine_policy *pol) {
  if (!pol || rtype != PB_RES_FONT || pol->remote_fonts_mode <= 0)
    return 0;
  if (!target_url ||
      (!pb_ng_strncaseeq(target_url, "http://", 7) &&
       !pb_ng_strncaseeq(target_url, "https://", 8)))
    return 0;
  if (pol->remote_fonts_mode >= 2)
    return 1;
  // Mode 1: first-party only (block third-party remote web fonts).
  if (!origin_url || origin_url[0] == '\0')
    return 0;
  return pb_net_is_same_site(origin_url, target_url) ? 0 : 1;
}

// #83: Inject Upgrade-Insecure-Requests: 1 on outbound HTTP/HTTPS requests.
static inline int pb_net_should_inject_upgrade_insecure(
    const char *url, const pb_engine_policy *pol) {
  if (!pol || !pol->inject_upgrade_insecure_requests || !url)
    return 0;
  return pb_ng_strncaseeq(url, "http://", 7) ||
         pb_ng_strncaseeq(url, "https://", 8);
}

// #83: Defensive baseline Content-Security-Policy injected on main-frame HTML
// responses only when the origin sends no CSP header at all.
static inline const char *pb_net_baseline_csp_value(
    int is_main_frame, int server_sent_csp, const pb_engine_policy *pol) {
  if (!pol || !pol->inject_baseline_csp || !is_main_frame || server_sent_csp)
    return NULL;
  return "object-src 'none'; base-uri 'none'";
}

// ============================================================================
// Wave 6 Hardening (#85 - #98): Link Headers, WS-Deflate, PAC URL & Server-Timing
// ============================================================================

// #87: Strip HTTP Link: response headers to stop pre-commit speculative
// preconnect/dns-prefetch/preload bypassing HTML <link> blocking (#60).
static inline int pb_net_should_strip_link_header(
    const char *header_name, const pb_engine_policy *pol) {
  if (!pol || !pol->strip_http_link_preload || !header_name)
    return 0;
  return pb_ng_strcaseeq(header_name, "Link");
}

// #88: Strip Sec-WebSocket-Extensions (permessage-deflate) to defeat
// CRIME/BREACH ciphertext-length side-channels on encrypted WebSockets.
static inline int pb_net_should_strip_ws_deflate_header(
    const char *header_name, const pb_engine_policy *pol) {
  if (!pol || !pol->disable_ws_deflate || !header_name)
    return 0;
  return pb_ng_strcaseeq(header_name, "Sec-WebSocket-Extensions");
}

// #92: Strip Server-Timing response headers under RFP so origin/CDN timing
// metadata cannot feed PerformanceResourceTiming.serverTiming XS-Leaks.
static inline int pb_net_should_strip_server_timing(
    const char *header_name, const pb_engine_policy *pol) {
  if (!pol || !pol->fp_resist_fingerprinting || !header_name)
    return 0;
  return pb_ng_strcaseeq(header_name, "Server-Timing");
}

// #89: Sanitize HTTP/HTTPS/WS/WSS URLs passed to Proxy PAC resolvers down to
// origin-only ("scheme://host[:port]/") so secret paths/queries never leak.
static inline int pb_net_sanitize_pac_url(const char *raw_url, char *out,
                                          size_t out_cap,
                                          const pb_engine_policy *pol) {
  if (!raw_url || !out || out_cap < 16)
    return 0;
  if (!pol || !pol->strip_pac_url_path) {
    snprintf(out, out_cap, "%s", raw_url);
    return 0;
  }
  const char *sep = strstr(raw_url, "://");
  if (!sep) {
    snprintf(out, out_cap, "%s", raw_url);
    return 0;
  }
  if (!pb_ng_strncaseeq(raw_url, "http://", 7) &&
      !pb_ng_strncaseeq(raw_url, "https://", 8) &&
      !pb_ng_strncaseeq(raw_url, "ws://", 5) &&
      !pb_ng_strncaseeq(raw_url, "wss://", 6)) {
    snprintf(out, out_cap, "%s", raw_url);
    return 0;
  }
  const char *auth_start = sep + 3;
  const char *auth_end = auth_start;
  while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
    ++auth_end;
  // Strip any embedded user:pass@ before copying host[:port].
  const char *host_start = auth_start;
  for (const char *p = auth_start; p < auth_end; ++p) {
    if (*p == '@')
      host_start = p + 1;
  }
  size_t scheme_len = (size_t)(sep - raw_url);
  size_t host_len = (size_t)(auth_end - host_start);
  if (scheme_len + 3 + host_len + 2 > out_cap) {
    snprintf(out, out_cap, "%s", raw_url);
    return 0;
  }
  memcpy(out, raw_url, scheme_len);
  memcpy(out + scheme_len, "://", 3);
  memcpy(out + scheme_len + 3, host_start, host_len);
  out[scheme_len + 3 + host_len] = '/';
  out[scheme_len + 3 + host_len + 1] = '\0';
  return strcmp(raw_url, out) != 0 ? 1 : 0;
}


// ============================================================================
// Unified FNV-1a 64-bit tracker/analytics/ad/session-replay/fingerprinting
// host classifier shared across CEF, pb_content, and pb-nojs.
// Zero plaintext third-party tracker domains appear in .rodata (100% FSDG).
// ============================================================================
static inline int pb_ng_bsearch_u64(const uint64_t *arr, size_t n, uint64_t v) {
  size_t lo = 0, hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] == v)
      return 1;
    if (arr[mid] < v)
      lo = mid + 1;
    else
      hi = mid;
  }
  return 0;
}

static inline int pb_net_is_tracker_host(const char *host, int level) {
  if (!host || host[0] == '\0' || level <= 0)
    return 0;
  static const uint64_t kTrackerHashes[] = {
      0x0069adf6b3f998fdULL, 0x01036236bb16b907ULL, 0x014840299f692891ULL,
      0x0149e89217d81891ULL, 0x021f10a1388acb4dULL, 0x02a5409306aa8179ULL,
      0x02cd5b4624591cb4ULL, 0x0337f5a69cac1b42ULL, 0x03df1c394de02727ULL,
      0x04063c7e4216291fULL, 0x0468e55251eb7afdULL, 0x073bf18439702016ULL,
      0x07e0bf259f10e035ULL, 0x08cd455cf97f15c2ULL, 0x08d2754087db1af3ULL,
      0x09d11132d2c926f8ULL, 0x0a021219f8a60a85ULL, 0x0c1708b1efd4b7c3ULL,
      0x0d066d40b1948b0bULL, 0x0ee6daee0427b3e9ULL, 0x0eeefd58364d5019ULL,
      0x1003d6c1f06056bfULL, 0x103018fe9cb3dde8ULL, 0x115bbbfdf9633003ULL,
      0x1182123cca062c07ULL, 0x1196ac5a306b1846ULL, 0x11f79ae49aadd467ULL,
      0x13d012e2dc067c8bULL, 0x156af5b2dec3494fULL, 0x158a8c548bdffd0fULL,
      0x15ed4a0d13571573ULL, 0x16162d2b80d0babbULL, 0x1670fc4a8027fc9eULL,
      0x1680b26c11516c94ULL, 0x188d47478a438de8ULL, 0x1896330cdb947a6dULL,
      0x192cf7c2224ee092ULL, 0x196c7c8228bba14cULL, 0x19f707763255cd2dULL,
      0x1a435829d70f7050ULL, 0x1ae80cad4bb5b845ULL, 0x1ba8c6586da62ec3ULL,
      0x1ca6e5fa839fcd54ULL, 0x1d3ceebba961fef7ULL, 0x1e29840aa8e4007cULL,
      0x21ebdb635ec71f58ULL, 0x220639f898f6c2cfULL, 0x23a06742ee830d37ULL,
      0x2451a3500b9b3142ULL, 0x257d5b113badbbedULL, 0x264229d09d661988ULL,
      0x2654ae35a56522cbULL, 0x273c7fb82c9c22b1ULL, 0x287ef76c18a83ba6ULL,
      0x28d6d8719ea43911ULL, 0x28d6e5cc09bfa832ULL, 0x298ac4882b06a679ULL,
      0x299a900bb19ce408ULL, 0x2aa2a17dfd172a42ULL, 0x2aea9418ede07b88ULL,
      0x2cd6cd1895d71880ULL, 0x2dd5f7b9e34558b3ULL, 0x2e0887451dd3c101ULL,
      0x2f598cfadac7ecb5ULL, 0x2fa6d60a6edd7b76ULL, 0x2faa04be2ef37842ULL,
      0x2ff40041f20a7f4dULL, 0x303a4fd58694722cULL, 0x30bf9835330f3ff7ULL,
      0x30cd57647864548fULL, 0x313ccb0df3936ea2ULL, 0x324265a328aa3d29ULL,
      0x328180a95154b4ceULL, 0x32daad281e15a568ULL, 0x32f174fc38fe575aULL,
      0x33178b7f508200e3ULL, 0x337cdf288eff827fULL, 0x33d78b3f29819203ULL,
      0x34378a225869cda2ULL, 0x35329e21fb0b76e0ULL, 0x36d1139d9e04df3dULL,
      0x375088239470116eULL, 0x375ad3ea88bc5c85ULL, 0x386d1978f704bb26ULL,
      0x3a8b4ead488050aeULL, 0x3b0a03268902fbf6ULL, 0x3b1f3f5b7109f374ULL,
      0x3b6a4801872dba92ULL, 0x3b70b9aa39ea8104ULL, 0x3b896738eb2f67f5ULL,
      0x3b8c4932da4ecf1aULL, 0x3be4082c81125017ULL, 0x3c85c126a0ff7690ULL,
      0x40423e5a95143234ULL, 0x421ec9eaa25e3c83ULL, 0x429525dbe6ec830eULL,
      0x42bf8166b3b81150ULL, 0x4530ee545f5a0dc2ULL, 0x455226e65886e557ULL,
      0x45ac130a3995576cULL, 0x45bab79c0cda433bULL, 0x460704bb8e009a65ULL,
      0x46da9a82f149d65cULL, 0x46f1185aad678726ULL, 0x477f810b8641386bULL,
      0x488126365703c3b3ULL, 0x488b00efc327eab8ULL, 0x4994bf44a89aa810ULL,
      0x4aa5249d9d29df32ULL, 0x4b31927ab39b5a49ULL, 0x4b5bc48fc4feb288ULL,
      0x4b6a38dee66e96e2ULL, 0x4bfea650b96a9686ULL, 0x4c340ec923d8fee1ULL,
      0x4cdc529cd2f7cab1ULL, 0x4d6747fdfe4c1bbbULL, 0x4e039ae0c9a6b757ULL,
      0x4e5a7859c6d4453aULL, 0x4ebb5669270b5d27ULL, 0x507baead5b634179ULL,
      0x51312ce61aa15a60ULL, 0x5239e73ce8d6a300ULL, 0x523cbff14d3f3e81ULL,
      0x523d0ef38b90b4ddULL, 0x528495a77dd54603ULL, 0x5325a5a631576c7eULL,
      0x532a18c9899fc39eULL, 0x546753141977c8fbULL, 0x5558d98f2adb54e5ULL,
      0x556b9c71212705daULL, 0x564e97c937a99eb5ULL, 0x56e456596cf4d6e0ULL,
      0x574104012cb57cf5ULL, 0x575ddb0006fb6f55ULL, 0x5958f2455605e0baULL,
      0x5d0a71319c58b97dULL, 0x5d4f5d454ec9ea56ULL, 0x5f28a1a3d84b78e0ULL,
      0x6273b3968a6d85c9ULL, 0x629b4ec429081b49ULL, 0x62d14f774bf5f32eULL,
      0x6329ee21ea38e5b1ULL, 0x6364596ea59716c8ULL, 0x65b91e5d0387dbc2ULL,
      0x667cfb453f2b40e0ULL, 0x675fb1589578e746ULL, 0x69394a7d7172b67fULL,
      0x699d8dd77d7306a8ULL, 0x69aae57277e42766ULL, 0x6a0a1a5c03b382b9ULL,
      0x6a7e348ea5fc3948ULL, 0x6c85ec944652f591ULL, 0x6ca2852e40975f5dULL,
      0x6ccc450f5de9a418ULL, 0x6d36fb179f6f4d63ULL, 0x6dd4552fa078d4b9ULL,
      0x6e32f6fff9cbca24ULL, 0x6e8246300cfb59eaULL, 0x6e9a9ee707cee8b6ULL,
      0x701ac0066526ee7eULL, 0x7325b524073971a4ULL, 0x73df9fd30fa30043ULL,
      0x7579a3c3825ba8a1ULL, 0x76062edf96229d66ULL, 0x76094dcc4e17b160ULL,
      0x7685ec112313f7dfULL, 0x772df404e873018dULL, 0x799af601542c5e5cULL,
      0x7abdef1cf7bc8526ULL, 0x7c1525d65d42d58eULL, 0x7da5404bd113322cULL,
      0x7daa9f7b1dc824f5ULL, 0x7e8d43cbcd9b983cULL, 0x7f16674a653ed245ULL,
      0x7f5696ab18b415afULL, 0x7fe6450a33f4a3ddULL, 0x80c746f0477a156bULL,
      0x811094f18a39b635ULL, 0x8126aa1ce7bc0c27ULL, 0x813e06fd44778b11ULL,
      0x817b021e574d9a4cULL, 0x81a103897cc6399dULL, 0x81f7de8cce79bee0ULL,
      0x82709d617a7a6ac1ULL, 0x82898d37b45627a8ULL, 0x828b7e444aec558bULL,
      0x82b0349c4f441284ULL, 0x839dd7031c78f7edULL, 0x83c1494ced431b76ULL,
      0x84232f4c871069fcULL, 0x8491a473af9ca8a6ULL, 0x852a97d05c5ec023ULL,
      0x85bc179c83c422f2ULL, 0x872df9c90fcd68bfULL, 0x879bc894ef3c429eULL,
      0x87eee14916736840ULL, 0x883808f8bb4d9466ULL, 0x89554349ff032cbdULL,
      0x8c2dfcdc917a0795ULL, 0x8eaac00a0f3a3668ULL, 0x8fb8983e736e4f18ULL,
      0x8feca56524c04d16ULL, 0x91ab05ab73380a28ULL, 0x91cb248915b1761cULL,
      0x924d3345e4a81cd2ULL, 0x9280952bea2e0a98ULL, 0x92817404ceef1d00ULL,
      0x931970ef326acf40ULL, 0x933478aff85a91adULL, 0x934fba9998da7263ULL,
      0x941f61af961bf8d3ULL, 0x94885a8c11be0e4eULL, 0x94922953893a0234ULL,
      0x969dc8650aa2019bULL, 0x9847d46001a28d70ULL, 0x984b9ba265487866ULL,
      0x99582eb2281f4c67ULL, 0x999d665eeaccad40ULL, 0x9a4b73cf0099457fULL,
      0x9aaa89c0a24c7735ULL, 0x9acecd2c66429f2aULL, 0x9adefa6c6c6c8e40ULL,
      0x9b5831a000fb98cdULL, 0x9c5feac4c016701fULL, 0x9cf9c3234a0dbe33ULL,
      0x9d3d531617dd8432ULL, 0x9d7ebc9e0e705c57ULL, 0x9d9967bb46c43a48ULL,
      0x9db839d0c5b0f6f7ULL, 0xa0fd735c4b5af91dULL, 0xa110d8213a0bbab1ULL,
      0xa1536240b433a600ULL, 0xa17e3e39987e3bd8ULL, 0xa17f21762ef0bc88ULL,
      0xa1e39289a12c8c5cULL, 0xa1eebf10a36918c8ULL, 0xa27ff2d4d5a582a1ULL,
      0xa2afdec68c43d3f6ULL, 0xa31e6de7b2c51c8eULL, 0xa3d5439863475b70ULL,
      0xa4c034f4dcaf9aceULL, 0xa60981593cf46435ULL, 0xa6558f54a2c2fd74ULL,
      0xa6cf5e3e2c248973ULL, 0xaa83255d630a59baULL, 0xab8d37940798498dULL,
      0xabfcf4e88ed1a9e1ULL, 0xacdcd983dc47c4e5ULL, 0xad5ae534774e611cULL,
      0xae5854ea7a81b65aULL, 0xaf6877799a9b134cULL, 0xb077ca255ed7c9c5ULL,
      0xb0903cefc9572ac8ULL, 0xb13c524447a2442cULL, 0xb259f2742f3e981cULL,
      0xb25d0b2d84468554ULL, 0xb664a730b34975e2ULL, 0xb6bc286e90a6268eULL,
      0xb7676bfd4a8df9d6ULL, 0xb7a3a864b84eb464ULL, 0xb7fad650d3a3e1eaULL,
      0xbb044a1263c0f011ULL, 0xbb3b812d51bcf232ULL, 0xbb996eb4a5f39325ULL,
      0xbd9e3a137e9a0575ULL, 0xbead3e7cbddb55feULL, 0xbfa4d41c06503b74ULL,
      0xc0b377589af24d31ULL, 0xc117edd45090d817ULL, 0xc12624691d3caa5aULL,
      0xc1f37fb24043b4a5ULL, 0xc3862266073d2a1eULL, 0xc47d08f2167bff62ULL,
      0xc4c03f35a5bfd70cULL, 0xc518125ccd3caedbULL, 0xc54b0010cdb3467fULL,
      0xc681a5f4927db320ULL, 0xc6f984871e5fab05ULL, 0xc77a87a8d8e55825ULL,
      0xc82fc08767db0056ULL, 0xc87157b430971a67ULL, 0xc9148ff84b504947ULL,
      0xcafa4ad593f74e0cULL, 0xcb03550cfcd0ee52ULL, 0xcb225b7ac379f104ULL,
      0xcb3b26b9bd731f7eULL, 0xcc004b318fc394a3ULL, 0xce44431f21a65d94ULL,
      0xceff4140b32b85bdULL, 0xd00ff8626ee2968eULL, 0xd03afdd2dbad2f27ULL,
      0xd1102ea9612a1f0eULL, 0xd1ab631f1c5f282dULL, 0xd25c0bd071ce9b15ULL,
      0xd2c29bd1598902a9ULL, 0xd429e64abf1e642aULL, 0xd4322a8173a40026ULL,
      0xd49e4f47c0881bf8ULL, 0xd4f32aaae363647eULL, 0xd5298d83a0370a57ULL,
      0xd5498f5906893b49ULL, 0xd5d032874b37e6d9ULL, 0xd60d0b0e656937b0ULL,
      0xd730fef356d28008ULL, 0xd76181b28506f77cULL, 0xd8054cd344a8d820ULL,
      0xd81e60442ddee594ULL, 0xd83635d229335424ULL, 0xd8471ab9faac1b3bULL,
      0xda1b4de0330443eaULL, 0xdb1a4d997d1cdf42ULL, 0xdb9b4eee30f86b50ULL,
      0xdba6a65079db2cb0ULL, 0xdc8c04cd127775cdULL, 0xdc999ef2a4ce7cb2ULL,
      0xdd9e68027949df78ULL, 0xddb81597d477d3aaULL, 0xdf40af39de411b23ULL,
      0xdf935c8d067b9a33ULL, 0xdfac1b5514d670f0ULL, 0xe0548ca42965416fULL,
      0xe10dfd5e1d7828e8ULL, 0xe113a9d8b7a3f16cULL, 0xe1b1ea6144c1cc2dULL,
      0xe1fd1ef5120ce6c9ULL, 0xe236225be7c2df9eULL, 0xe3532fdd68bca246ULL,
      0xe379e59c4f33ccefULL, 0xe63f809aeb2c5f9aULL, 0xe67a3446c6f6ec9eULL,
      0xe6a0ccde0716cc14ULL, 0xe6d4ff08cfb80508ULL, 0xe7f74f7ff7a0cccaULL,
      0xe84db745edf43212ULL, 0xe8869d237e6ff889ULL, 0xe8edee84a511094dULL,
      0xe8ee6cd5b6e4bde0ULL, 0xe965a38279253ff4ULL, 0xe9a315c9fc075ecfULL,
      0xeac800b2090edbd4ULL, 0xeb08e42efb3a261aULL, 0xeb8306e373e45ec3ULL,
      0xeb8946c2858f0cf0ULL, 0xec8ad060045127cdULL, 0xecc52cbb6b50dc89ULL,
      0xed515bee0ad04d16ULL, 0xefbc6e22eba81b54ULL, 0xf015aca9c94696eaULL,
      0xf06df3387db520c9ULL, 0xf0d71a46be9ad31bULL, 0xf16edead4dfe9172ULL,
      0xf2891d29733e3277ULL, 0xf40f014bb88424d9ULL, 0xf51e4d878be80d29ULL,
      0xf56c3cb2d99608efULL, 0xf57538803bd8d91eULL, 0xf7b9321d0b7487efULL,
      0xf837acac76467f2aULL, 0xf9bcc00e2be20a5eULL, 0xfa6ac0cc9293834aULL,
      0xfa8b738039c29dbcULL, 0xfb2a95a79ae464deULL, 0xfbc8534f57ba85a1ULL,
      0xfd2d9c1d7af994daULL, 0xfd3d2d51f0fb4b97ULL, 0xfd7151d20fd36bf2ULL,
      0xfec3678d7ff5efd2ULL, 0xff2615aefaed3ff2ULL,
  };
  const size_t kCount = sizeof(kTrackerHashes) / sizeof(kTrackerHashes[0]);
  const char *p = host;
  while (*p != '\0') {
    size_t rem = strlen(p);
    if (pb_ng_bsearch_u64(kTrackerHashes, kCount, pb_ng_fnv1a64(p, rem)))
      return 1;
    const char *dot = strchr(p, '.');
    if (!dot)
      break;
    p = dot + 1;
  }
  // Strict mode (>= 2) also catches common first-party tracker subdomains
  // like metrics.*, telemetry.*, tracker.*, pixel.*, ads.*.
  if (level >= 2) {
    static const char *const kStrictPrefixes[] = {
        "telemetry.", "metrics.", "analytics.", "pixel.",
        "adservice.", "ads.",     "track.",     "tracker.",
    };
    for (size_t i = 0; i < sizeof(kStrictPrefixes) / sizeof(kStrictPrefixes[0]); ++i) {
      size_t plen = strlen(kStrictPrefixes[i]);
      if (pb_ng_strncaseeq(host, kStrictPrefixes[i], plen))
        return 1;
    }
  }
  return 0;
}

static inline int pb_net_is_tracker_url(const char *url, int level) {
  char host[512];
  if (!pb_net_extract_host(url, host, sizeof(host)))
    return 0;
  return pb_net_is_tracker_host(host, level);
}

#endif // PB_NET_GUARD_H
