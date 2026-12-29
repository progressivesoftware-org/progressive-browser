// SPDX-License-Identifier: AGPL-3.0-only
// pb_sha256.h: Clean-room pure-C11 FIPS 180-4 SHA-256 digest and session
// TLS TOFU (Trust-On-First-Use) certificate leaf-fingerprint anomaly detector.
// Shared across CEF, direct //content/, and pb-nojs with zero external deps.
#ifndef PB_SHA256_H
#define PB_SHA256_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline uint32_t pb_sha256_rotr(uint32_t x, unsigned n) {
  return (x >> n) | (x << (32u - n));
}

static inline void pb_sha256_transform(uint32_t st[8], const uint8_t blk[64]) {
  static const uint32_t k[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
      0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
      0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
      0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
      0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
      0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
      0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
      0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
      0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
  uint32_t w[64];
  for (int i = 0; i < 16; ++i) {
    w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
           ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
  }
  for (int i = 16; i < 64; ++i) {
    uint32_t s0 = pb_sha256_rotr(w[i - 15], 7) ^ pb_sha256_rotr(w[i - 15], 18) ^
                  (w[i - 15] >> 3);
    uint32_t s1 = pb_sha256_rotr(w[i - 2], 17) ^ pb_sha256_rotr(w[i - 2], 19) ^
                  (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
  for (int i = 0; i < 64; ++i) {
    uint32_t S1 =
        pb_sha256_rotr(e, 6) ^ pb_sha256_rotr(e, 11) ^ pb_sha256_rotr(e, 25);
    uint32_t ch = (e & f) ^ ((~e) & g);
    uint32_t t1 = h + S1 + ch + k[i] + w[i];
    uint32_t S0 =
        pb_sha256_rotr(a, 2) ^ pb_sha256_rotr(a, 13) ^ pb_sha256_rotr(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  st[0] += a;
  st[1] += b;
  st[2] += c;
  st[3] += d;
  st[4] += e;
  st[5] += f;
  st[6] += g;
  st[7] += h;
}

static inline void pb_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
  uint32_t st[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  size_t off = 0;
  while (len - off >= 64) {
    pb_sha256_transform(st, data + off);
    off += 64;
  }
  uint8_t tail[128];
  memset(tail, 0, sizeof(tail));
  size_t rem = len - off;
  if (rem > 0 && data)
    memcpy(tail, data + off, rem);
  tail[rem] = 0x80u;
  size_t total_blk = (rem < 56) ? 64 : 128;
  uint64_t bitlen = (uint64_t)len * 8ULL;
  for (int i = 0; i < 8; ++i)
    tail[total_blk - 1 - (size_t)i] = (uint8_t)((bitlen >> (i * 8)) & 0xFFu);
  pb_sha256_transform(st, tail);
  if (total_blk == 128)
    pb_sha256_transform(st, tail + 64);
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = (uint8_t)((st[i] >> 24) & 0xFFu);
    out[i * 4 + 1] = (uint8_t)((st[i] >> 16) & 0xFFu);
    out[i * 4 + 2] = (uint8_t)((st[i] >> 8) & 0xFFu);
    out[i * 4 + 3] = (uint8_t)(st[i] & 0xFFu);
  }
}

static inline void pb_sha256_colon_hex(const uint8_t *data, size_t len,
                                       char *out, size_t out_cap) {
  if (!out || out_cap == 0)
    return;
  out[0] = '\0';
  uint8_t dig[32];
  pb_sha256(data, len, dig);
  static const char kHex[] = "0123456789ABCDEF";
  size_t pos = 0;
  for (int i = 0; i < 32 && pos + 3 < out_cap; ++i) {
    if (i > 0 && pos + 1 < out_cap)
      out[pos++] = ':';
    out[pos++] = kHex[(dig[i] >> 4) & 0xFu];
    out[pos++] = kHex[dig[i] & 0xFu];
  }
  out[pos] = '\0';
}

// ---- Session TLS TOFU (Trust-On-First-Use) Certificate Pin Anomaly Detector
// Records the first-seen leaf certificate SHA-256 fingerprint for each HTTPS
// host in the active session. If a host's certificate unexpectedly changes
// mid-session, returns 1 so about:certificate flags a possible MITM/rotation.
#define PB_TLS_TOFU_MAX 128

typedef struct pb_tls_tofu_entry {
  char host[128];
  char fp[96];
} pb_tls_tofu_entry;

static pthread_mutex_t g_pb_tofu_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_tls_tofu_entry g_pb_tofu[PB_TLS_TOFU_MAX];
static int g_pb_tofu_count = 0;

static inline void pb_tls_tofu_clear(void) {
  pthread_mutex_lock(&g_pb_tofu_mu);
  g_pb_tofu_count = 0;
  pthread_mutex_unlock(&g_pb_tofu_mu);
}

// Returns 0 if host is new or matches pinned fingerprint; 1 if changed!
static inline int pb_tls_tofu_check(const char *host, const char *fp) {
  if (!host || !host[0] || !fp || !fp[0])
    return 0;
  int changed = 0;
  pthread_mutex_lock(&g_pb_tofu_mu);
  int found = -1;
  for (int i = 0; i < g_pb_tofu_count; ++i) {
    if (strcmp(g_pb_tofu[i].host, host) == 0) {
      found = i;
      break;
    }
  }
  if (found >= 0) {
    if (strcmp(g_pb_tofu[found].fp, fp) != 0)
      changed = 1;
  } else {
    int slot = g_pb_tofu_count < PB_TLS_TOFU_MAX ? g_pb_tofu_count++
                                                 : (PB_TLS_TOFU_MAX - 1);
    snprintf(g_pb_tofu[slot].host, sizeof(g_pb_tofu[slot].host), "%s", host);
    snprintf(g_pb_tofu[slot].fp, sizeof(g_pb_tofu[slot].fp), "%s", fp);
  }
  pthread_mutex_unlock(&g_pb_tofu_mu);
  return changed;
}

#ifdef __cplusplus
}
#endif

#endif // PB_SHA256_H
