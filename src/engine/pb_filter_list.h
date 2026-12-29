// SPDX-License-Identifier: AGPL-3.0-only
// pb_filter_list.h: Clean-room pure-C11 native Adblock Plus / uBlock Origin /
// hosts-file network filter engine for Progressive Browser.
// Supports:
//   - Standard hosts files: "0.0.0.0 tracker.example", "127.0.0.1 ad.example"
//   - ABP/uBO domain anchor rules: "||ads.example^" (O(log N) FNV-1a lookup)
//   - ABP/uBO exception rules: "@@||allowed.example^" (always takes precedence)
//   - Rich option modifiers: $third-party, $~third-party/$first-party, $script,
//     $image, $stylesheet, $subdocument, $xmlhttprequest/$xhr, $font, $media,
//     $websocket, $ping, $domain=a.com|b.com|~c.com
//   - Substring URL rules: "/pixel.gif", "||cdn.example/track.js"
// Works identically across CEF, direct //content/, and pb-nojs (Zero-JS).
#ifndef PB_FILTER_LIST_H
#define PB_FILTER_LIST_H

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

// Resource type bitmask compatible with PB_DNR_RT_*
enum {
  PB_FL_RT_MAIN_FRAME = 1u << 0,
  PB_FL_RT_SUB_FRAME = 1u << 1,
  PB_FL_RT_STYLESHEET = 1u << 2,
  PB_FL_RT_SCRIPT = 1u << 3,
  PB_FL_RT_IMAGE = 1u << 4,
  PB_FL_RT_FONT = 1u << 5,
  PB_FL_RT_XHR = 1u << 6,
  PB_FL_RT_PING = 1u << 7,
  PB_FL_RT_MEDIA = 1u << 8,
  PB_FL_RT_WEBSOCKET = 1u << 9,
  PB_FL_RT_OTHER = 1u << 10,
};

#define PB_FL_MAX_DOMAIN_HASHES 65536
#define PB_FL_MAX_ALLOW_HASHES 4096
#define PB_FL_MAX_RICH_RULES 2048

typedef struct pb_fl_rich_rule {
  int is_exception;          // 1 if @@ rule
  int is_domain_anchor;      // 1 if || pattern
  int party_mode;            // 0=any, 1=first-party, 2=third-party
  unsigned int rt_include;   // 0=any
  unsigned int rt_exclude;
  char pattern[160];
  char domains_inc[192];     // pipe-separated included initiator domains
  char domains_exc[192];     // pipe-separated excluded initiator domains
} pb_fl_rich_rule;

typedef struct pb_fl_engine {
  uint64_t *block_hashes;
  size_t block_hash_count;
  size_t block_hash_cap;

  uint64_t *allow_hashes;
  size_t allow_hash_count;
  size_t allow_hash_cap;

  pb_fl_rich_rule *rich;
  size_t rich_count;
  size_t rich_cap;

  int sorted;
  int total_hits;
} pb_fl_engine;

static inline uint64_t pb_fl_fnv1a64(const char *s, size_t len) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c >= 'A' && c <= 'Z')
      c = (unsigned char)(c - 'A' + 'a');
    h ^= (uint64_t)c;
    h *= 1099511628211ULL;
  }
  return h;
}

static inline int pb_fl_cmp_u64(const void *a, const void *b) {
  uint64_t va = *(const uint64_t *)a;
  uint64_t vb = *(const uint64_t *)b;
  return (va > vb) - (va < vb);
}

static inline int pb_fl_bsearch_u64(const uint64_t *arr, size_t n, uint64_t v) {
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

static inline void pb_fl_init(pb_fl_engine *e) {
  if (!e)
    return;
  memset(e, 0, sizeof(*e));
}

static inline void pb_fl_free(pb_fl_engine *e) {
  if (!e)
    return;
  free(e->block_hashes);
  free(e->allow_hashes);
  free(e->rich);
  memset(e, 0, sizeof(*e));
}

static inline void pb_fl_push_hash(uint64_t **arr, size_t *cnt, size_t *cap,
                                   size_t max_lim, uint64_t h) {
  if (*cnt >= max_lim)
    return;
  if (*cnt == *cap) {
    size_t nc = *cap ? (*cap * 2) : 256;
    if (nc > max_lim)
      nc = max_lim;
    uint64_t *na = (uint64_t *)realloc(*arr, nc * sizeof(uint64_t));
    if (!na)
      return;
    *arr = na;
    *cap = nc;
  }
  (*arr)[(*cnt)++] = h;
}

static inline void pb_fl_push_rich(pb_fl_engine *e, const pb_fl_rich_rule *r) {
  if (e->rich_count >= PB_FL_MAX_RICH_RULES)
    return;
  if (e->rich_count == e->rich_cap) {
    size_t nc = e->rich_cap ? (e->rich_cap * 2) : 64;
    if (nc > PB_FL_MAX_RICH_RULES)
      nc = PB_FL_MAX_RICH_RULES;
    pb_fl_rich_rule *nr =
        (pb_fl_rich_rule *)realloc(e->rich, nc * sizeof(pb_fl_rich_rule));
    if (!nr)
      return;
    e->rich = nr;
    e->rich_cap = nc;
  }
  e->rich[e->rich_count++] = *r;
}

static inline int pb_fl_is_valid_host_token(const char *s, size_t len) {
  if (len < 3 || len > 253)
    return 0;
  int has_dot = 0;
  for (size_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c == '.') {
      has_dot = 1;
    } else if (!isalnum(c) && c != '-' && c != '_') {
      return 0;
    }
  }
  return has_dot;
}

static inline unsigned int pb_fl_parse_rt_token(const char *tok, size_t len) {
  if (len == 6 && strncasecmp(tok, "script", 6) == 0) return PB_FL_RT_SCRIPT;
  if (len == 5 && strncasecmp(tok, "image", 5) == 0) return PB_FL_RT_IMAGE;
  if (len == 10 && strncasecmp(tok, "stylesheet", 10) == 0) return PB_FL_RT_STYLESHEET;
  if (len == 3 && strncasecmp(tok, "css", 3) == 0) return PB_FL_RT_STYLESHEET;
  if (len == 11 && strncasecmp(tok, "subdocument", 11) == 0) return PB_FL_RT_SUB_FRAME;
  if (len == 5 && strncasecmp(tok, "frame", 5) == 0) return PB_FL_RT_SUB_FRAME;
  if (len == 14 && strncasecmp(tok, "xmlhttprequest", 14) == 0) return PB_FL_RT_XHR;
  if (len == 3 && strncasecmp(tok, "xhr", 3) == 0) return PB_FL_RT_XHR;
  if (len == 4 && strncasecmp(tok, "font", 4) == 0) return PB_FL_RT_FONT;
  if (len == 5 && strncasecmp(tok, "media", 5) == 0) return PB_FL_RT_MEDIA;
  if (len == 9 && strncasecmp(tok, "websocket", 9) == 0) return PB_FL_RT_WEBSOCKET;
  if (len == 4 && strncasecmp(tok, "ping", 4) == 0) return PB_FL_RT_PING;
  if (len == 8 && strncasecmp(tok, "document", 8) == 0) return PB_FL_RT_MAIN_FRAME;
  if (len == 5 && strncasecmp(tok, "other", 5) == 0) return PB_FL_RT_OTHER;
  return 0u;
}

static inline void pb_fl_append_pipe(char *dst, size_t cap, const char *tok,
                                     size_t len) {
  size_t cur = strlen(dst);
  if (len == 0 || cur + (cur ? 1 : 0) + len + 1 >= cap)
    return;
  if (cur > 0)
    dst[cur++] = '|';
  memcpy(dst + cur, tok, len);
  dst[cur + len] = '\0';
}

// Parse a single line from an ABP/uBO filter list or hosts file.
// Returns 1 if a rule was added, 0 if comment/cosmetic/empty/unsupported.
static inline int pb_fl_parse_line(pb_fl_engine *e, const char *line) {
  if (!e || !line)
    return 0;
  while (*line == ' ' || *line == '\t')
    ++line;
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                     line[len - 1] == ' ' || line[len - 1] == '\t'))
    --len;
  if (len == 0 || line[0] == '!' || line[0] == '#' || line[0] == '[')
    return 0;

  // Skip cosmetic / scriptlet rules (##, #@#, #?#).
  if (strstr(line, "##") || strstr(line, "#@#") || strstr(line, "#?#"))
    return 0;

  // 1. Standard hosts file line: "0.0.0.0 host.tld" or "127.0.0.1 host.tld"
  if (strncmp(line, "0.0.0.0 ", 8) == 0 || strncmp(line, "0.0.0.0\t", 8) == 0 ||
      strncmp(line, "127.0.0.1 ", 10) == 0 ||
      strncmp(line, "127.0.0.1\t", 10) == 0) {
    const char *p = (line[0] == '0') ? (line + 8) : (line + 10);
    while (*p == ' ' || *p == '\t')
      ++p;
    const char *end = p;
    while (*end && *end != ' ' && *end != '\t' && *end != '#' && *end != '\r' &&
           *end != '\n')
      ++end;
    size_t hlen = (size_t)(end - p);
    if (pb_fl_is_valid_host_token(p, hlen) &&
        strncasecmp(p, "localhost", 9) != 0) {
      pb_fl_push_hash(&e->block_hashes, &e->block_hash_count,
                      &e->block_hash_cap, PB_FL_MAX_DOMAIN_HASHES,
                      pb_fl_fnv1a64(p, hlen));
      e->sorted = 0;
      return 1;
    }
    return 0;
  }

  // 2. ABP / uBlock Origin network rule
  int is_exc = 0;
  const char *p = line;
  if (len >= 2 && p[0] == '@' && p[1] == '@') {
    is_exc = 1;
    p += 2;
    len -= 2;
  }

  // Split optional $options suffix
  const char *dollar = NULL;
  for (size_t i = 0; i < len; ++i) {
    if (p[i] == '$') {
      dollar = p + i;
      break;
    }
  }
  size_t pat_len = dollar ? (size_t)(dollar - p) : len;
  if (pat_len == 0)
    return 0;

  int is_dom = 0;
  if (pat_len >= 2 && p[0] == '|' && p[1] == '|') {
    is_dom = 1;
    p += 2;
    pat_len -= 2;
  }

  // Strip single trailing '^' separator if present on domain anchor
  size_t clean_len = pat_len;
  if (is_dom && clean_len > 0 && p[clean_len - 1] == '^')
    clean_len--;

  // Fast path: pure domain rule ("||tracker.example^" or "@@||safe.example^")
  if (is_dom && !dollar && pb_fl_is_valid_host_token(p, clean_len)) {
    uint64_t h = pb_fl_fnv1a64(p, clean_len);
    if (is_exc) {
      pb_fl_push_hash(&e->allow_hashes, &e->allow_hash_count,
                      &e->allow_hash_cap, PB_FL_MAX_ALLOW_HASHES, h);
    } else {
      pb_fl_push_hash(&e->block_hashes, &e->block_hash_count,
                      &e->block_hash_cap, PB_FL_MAX_DOMAIN_HASHES, h);
    }
    e->sorted = 0;
    return 1;
  }

  // Rich rule with path or $options
  if (clean_len == 0 || clean_len >= 160)
    return 0;
  pb_fl_rich_rule r;
  memset(&r, 0, sizeof(r));
  r.is_exception = is_exc;
  r.is_domain_anchor = is_dom;
  memcpy(r.pattern, p, clean_len);
  r.pattern[clean_len] = '\0';

  if (dollar) {
    const char *opt = dollar + 1;
    const char *end = p + (len - (size_t)(p - (is_exc ? line + 2 : line)));
    while (end > opt && (end[-1] == '\r' || end[-1] == '\n' ||
                         end[-1] == ' ' || end[-1] == '\t'))
      --end;
    while (opt < end) {
      const char *comma = opt;
      while (comma < end && *comma != ',' && *comma != '\r' && *comma != '\n')
        ++comma;
      size_t olen = (size_t)(comma - opt);
      if (olen > 0) {
        if ((olen == 11 && strncasecmp(opt, "third-party", 11) == 0) ||
            (olen == 2 && strncasecmp(opt, "3p", 2) == 0)) {
          r.party_mode = 2;
        } else if ((olen == 12 && strncasecmp(opt, "~third-party", 12) == 0) ||
                   (olen == 11 && strncasecmp(opt, "first-party", 11) == 0) ||
                   (olen == 2 && strncasecmp(opt, "1p", 2) == 0)) {
          r.party_mode = 1;
        } else if (olen > 7 && strncasecmp(opt, "domain=", 7) == 0) {
          const char *dp = opt + 7;
          const char *dend = opt + olen;
          while (dp < dend) {
            const char *bar = dp;
            while (bar < dend && *bar != '|')
              ++bar;
            size_t dlen = (size_t)(bar - dp);
            if (dlen > 1 && dp[0] == '~')
              pb_fl_append_pipe(r.domains_exc, sizeof(r.domains_exc), dp + 1,
                                dlen - 1);
            else if (dlen > 0)
              pb_fl_append_pipe(r.domains_inc, sizeof(r.domains_inc), dp, dlen);
            dp = (bar < dend) ? (bar + 1) : dend;
          }
        } else if (opt[0] == '~' && olen > 1) {
          r.rt_exclude |= pb_fl_parse_rt_token(opt + 1, olen - 1);
        } else {
          r.rt_include |= pb_fl_parse_rt_token(opt, olen);
        }
      }
      opt = (comma < end && *comma == ',') ? (comma + 1) : end;
    }
  }
  pb_fl_push_rich(e, &r);
  return 1;
}

static inline void pb_fl_finalize(pb_fl_engine *e) {
  if (!e || e->sorted)
    return;
  if (e->block_hash_count > 1) {
    qsort(e->block_hashes, e->block_hash_count, sizeof(uint64_t),
          pb_fl_cmp_u64);
    size_t w = 1;
    for (size_t i = 1; i < e->block_hash_count; ++i) {
      if (e->block_hashes[i] != e->block_hashes[w - 1])
        e->block_hashes[w++] = e->block_hashes[i];
    }
    e->block_hash_count = w;
  }
  if (e->allow_hash_count > 1) {
    qsort(e->allow_hashes, e->allow_hash_count, sizeof(uint64_t),
          pb_fl_cmp_u64);
    size_t w = 1;
    for (size_t i = 1; i < e->allow_hash_count; ++i) {
      if (e->allow_hashes[i] != e->allow_hashes[w - 1])
        e->allow_hashes[w++] = e->allow_hashes[i];
    }
    e->allow_hash_count = w;
  }
  e->sorted = 1;
}

static inline size_t pb_fl_load_text(pb_fl_engine *e, const char *text) {
  if (!e || !text)
    return 0;
  size_t added = 0;
  const char *p = text;
  while (*p) {
    const char *nl = strchr(p, '\n');
    size_t l = nl ? (size_t)(nl - p) : strlen(p);
    char buf[512];
    if (l > 0 && l < sizeof(buf)) {
      memcpy(buf, p, l);
      buf[l] = '\0';
      added += (size_t)pb_fl_parse_line(e, buf);
    }
    if (!nl)
      break;
    p = nl + 1;
  }
  pb_fl_finalize(e);
  return added;
}

static inline size_t pb_fl_load_file(pb_fl_engine *e, const char *path) {
  if (!e || !path || !path[0])
    return 0;
  FILE *f = fopen(path, "rb");
  if (!f)
    return 0;
  size_t added = 0;
  char line[512];
  while (fgets(line, sizeof(line), f)) {
    added += (size_t)pb_fl_parse_line(e, line);
  }
  fclose(f);
  pb_fl_finalize(e);
  return added;
}

static inline void pb_fl_extract_host(const char *url, char *out, size_t cap) {
  if (!out || cap == 0)
    return;
  out[0] = '\0';
  if (!url)
    return;
  const char *sep = strstr(url, "://");
  const char *p = sep ? (sep + 3) : url;
  size_t i = 0;
  while (p[i] && p[i] != '/' && p[i] != '?' && p[i] != '#' && p[i] != ':' &&
         i + 1 < cap) {
    char c = p[i];
    out[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    ++i;
  }
  out[i] = '\0';
}

static inline int pb_fl_host_in_pipe(const char *host, const char *pipe_list) {
  if (!host || !host[0] || !pipe_list || !pipe_list[0])
    return 0;
  size_t hl = strlen(host);
  const char *p = pipe_list;
  while (*p) {
    const char *bar = strchr(p, '|');
    size_t dl = bar ? (size_t)(bar - p) : strlen(p);
    if (dl > 0 && hl >= dl && strncasecmp(host + (hl - dl), p, dl) == 0 &&
        (hl == dl || host[hl - dl - 1] == '.'))
      return 1;
    if (!bar)
      break;
    p = bar + 1;
  }
  return 0;
}

static inline int pb_fl_same_site(const char *h1, const char *h2) {
  if (!h1 || !h1[0] || !h2 || !h2[0])
    return 1;
  if (strcasecmp(h1, h2) == 0)
    return 1;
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

static inline int pb_fl_host_matches_table(const uint64_t *tbl, size_t n,
                                           const char *host) {
  if (!tbl || n == 0 || !host || !host[0])
    return 0;
  const char *p = host;
  while (*p) {
    uint64_t h = pb_fl_fnv1a64(p, strlen(p));
    if (pb_fl_bsearch_u64(tbl, n, h))
      return 1;
    const char *dot = strchr(p, '.');
    if (!dot)
      break;
    p = dot + 1;
  }
  return 0;
}

static inline int pb_fl_rich_matches(const pb_fl_rich_rule *r, const char *url,
                                     const char *host, const char *init_host,
                                     unsigned int rt_bit) {
  if (r->rt_include != 0u && rt_bit != 0u && (r->rt_include & rt_bit) == 0u)
    return 0;
  if (r->rt_exclude != 0u && rt_bit != 0u && (r->rt_exclude & rt_bit) != 0u)
    return 0;
  if (r->party_mode != 0 && init_host[0] != '\0') {
    int same = pb_fl_same_site(host, init_host);
    if (r->party_mode == 1 && !same)
      return 0;
    if (r->party_mode == 2 && same)
      return 0;
  }
  if (r->domains_inc[0] != '\0' && !pb_fl_host_in_pipe(init_host, r->domains_inc))
    return 0;
  if (r->domains_exc[0] != '\0' && pb_fl_host_in_pipe(init_host, r->domains_exc))
    return 0;
  if (r->is_domain_anchor) {
    if (strchr(r->pattern, '/') != NULL)
      return strstr(url, r->pattern) != NULL;
    size_t hl = strlen(host), pl = strlen(r->pattern);
    return (hl >= pl && strcasecmp(host + (hl - pl), r->pattern) == 0 &&
            (hl == pl || host[hl - pl - 1] == '.'));
  }
  return strstr(url, r->pattern) != NULL;
}

// Evaluates filter engine: returns 1 if BLOCKED, 0 if ALLOWED/no match.
// Exception rules (@@) always take precedence over block rules.
static inline int pb_fl_should_block(pb_fl_engine *e, const char *url,
                                     const char *initiator_url,
                                     unsigned int rt_bit) {
  if (!e || !url || !url[0])
    return 0;
  if (!e->sorted)
    pb_fl_finalize(e);
  if (e->block_hash_count == 0 && e->rich_count == 0)
    return 0;
  char host[256] = "";
  char init_host[256] = "";
  pb_fl_extract_host(url, host, sizeof(host));
  if (initiator_url && initiator_url[0])
    pb_fl_extract_host(initiator_url, init_host, sizeof(init_host));
  if (!host[0])
    return 0;

  // 1. Check fast host-level @@ exceptions first.
  if (pb_fl_host_matches_table(e->allow_hashes, e->allow_hash_count, host))
    return 0;

  // 2. Check rich @@ exceptions.
  for (size_t i = 0; i < e->rich_count; ++i) {
    if (e->rich[i].is_exception &&
        pb_fl_rich_matches(&e->rich[i], url, host, init_host, rt_bit))
      return 0;
  }

  // 3. Fast O(log N) domain hash match (hosts files + ||domain^).
  if (pb_fl_host_matches_table(e->block_hashes, e->block_hash_count, host)) {
    e->total_hits++;
    return 1;
  }

  // 4. Rich block rules.
  for (size_t i = 0; i < e->rich_count; ++i) {
    if (!e->rich[i].is_exception &&
        pb_fl_rich_matches(&e->rich[i], url, host, init_host, rt_bit)) {
      e->total_hits++;
      return 1;
    }
  }
  return 0;
}

// ---- Process-Wide Thread-Safe Filter List Registry -------------------------

static pthread_mutex_t g_pb_fl_mu = PTHREAD_MUTEX_INITIALIZER;
static pb_fl_engine g_pb_fl_global = {0};

static inline size_t pb_fl_global_load_dir(const char *filters_dir) {
  pthread_mutex_lock(&g_pb_fl_mu);
  pb_fl_free(&g_pb_fl_global);
  pb_fl_init(&g_pb_fl_global);
  size_t total = 0;
  if (filters_dir && filters_dir[0]) {
    mkdir(filters_dir, 0700);
    DIR *d = opendir(filters_dir);
    if (d) {
      struct dirent *ent = NULL;
      while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.')
          continue;
        size_t nl = strlen(ent->d_name);
        if (nl < 4 || strcasecmp(ent->d_name + nl - 4, ".txt") != 0)
          continue;
        char fpath[PATH_MAX];
        snprintf(fpath, sizeof(fpath), "%s/%s", filters_dir, ent->d_name);
        total += pb_fl_load_file(&g_pb_fl_global, fpath);
      }
      closedir(d);
    }
  }
  pb_fl_finalize(&g_pb_fl_global);
  pthread_mutex_unlock(&g_pb_fl_mu);
  return total;
}

static inline int pb_fl_global_should_block(const char *url,
                                            const char *initiator_url,
                                            unsigned int rt_bit) {
  pthread_mutex_lock(&g_pb_fl_mu);
  int blk = pb_fl_should_block(&g_pb_fl_global, url, initiator_url, rt_bit);
  pthread_mutex_unlock(&g_pb_fl_mu);
  return blk;
}

static inline size_t pb_fl_global_rule_count(void) {
  pthread_mutex_lock(&g_pb_fl_mu);
  size_t n = g_pb_fl_global.block_hash_count + g_pb_fl_global.allow_hash_count +
             g_pb_fl_global.rich_count;
  pthread_mutex_unlock(&g_pb_fl_mu);
  return n;
}

#ifdef __cplusplus
}
#endif

#endif // PB_FILTER_LIST_H
