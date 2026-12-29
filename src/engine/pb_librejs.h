// SPDX-License-Identifier: AGPL-3.0-only
// pb_librejs.h: native GNU LibreJS-compatible Free JavaScript License Verifier
// in pure C11 (zero external dependencies).
//
// Evaluates JavaScript source text against the GNU LibreJS criteria:
//   1. @license magnet:?xt=urn:btih:... / @license-end FSF free-license URIs
//   2. SPDX-License-Identifier: expressions (verifying all required clauses
//      under AND/OR are FSF-approved free software licenses)
//   3. @licstart / @licend notice blocks naming an FSF-approved free license
//   4. GNU LibreJS trivial-script heuristic (short, non-obfuscated scripts
//      without eval/Function/network/dynamic-script primitives)
//
// Modes (pb_engine_policy.librejs_mode):
//   0 = Off
//   1 = Audit (classify & report free vs non-free scripts without blocking)
//   2 = Enforce (allow only verified free/trivial JS; block proprietary JS)
#ifndef PB_LIBREJS_H
#define PB_LIBREJS_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pb_engine_capi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum pb_librejs_verdict {
  PB_LIBREJS_NONFREE = 0,
  PB_LIBREJS_FREE_MAGNET = 1,
  PB_LIBREJS_FREE_SPDX = 2,
  PB_LIBREJS_FREE_LICSTART = 3,
  PB_LIBREJS_TRIVIAL = 4,
} pb_librejs_verdict;

static inline int pb_ljs_strncaseeq(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)b[i];
    if (tolower(ca) != tolower(cb))
      return 0;
    if (ca == '\0')
      return 1;
  }
  return 1;
}

static inline const char *pb_ljs_find_ci(const char *hay, size_t hay_len,
                                         const char *needle) {
  size_t nlen = strlen(needle);
  if (nlen == 0 || nlen > hay_len)
    return NULL;
  for (size_t i = 0; i + nlen <= hay_len; ++i) {
    if (pb_ljs_strncaseeq(hay + i, needle, nlen))
      return hay + i;
  }
  return NULL;
}

// Official GNU LibreJS Magnet URI BTIH hashes (40-hex lowercase SHA-1 infohashes)
// published by the Free Software Foundation for free JavaScript licenses.
typedef struct pb_ljs_magnet_entry {
  const char *btih;
  const char *spdx_name;
} pb_ljs_magnet_entry;

static inline const char *pb_ljs_lookup_magnet_btih(const char *btih40) {
  static const pb_ljs_magnet_entry kMagnets[] = {
      {"1f739d935676111cfff4b4693e3816e664797050", "GPL-3.0-or-later"},
      {"0ef1b8170b3b615170af270def6427c317705f85", "LGPL-3.0-or-later"},
      {"5305d91886084f776adcf57509a648432709a7c7", "AGPL-3.0-or-later"},
      {"8e4f440f4c65981c5bf93c76d35135ba5064d8b7", "Apache-2.0"},
      {"d3de99b316180f23632e10a70f6f8368f8452300", "MPL-2.0"},
      {"3877d6d54b3accd4bc32f8a48bf32ebc0901502a", "MPL-2.0"},
      {"d3fc0a912a98586958e3eb9f5e6e023c6c2b4f21", "GPL-2.0-or-later"},
      {"cf05388f2679ee054f2beb29a391d25f4e673ac3", "MIT"},
      {"0b31508aeb0634b347b8270c7bee4d411b5d4109", "AGPL-3.0-only"},
      {"c80d50af7d3db9be66a4d0a86db0286e4fd33292", "BSD-3-Clause"},
      {"87f119ba0b429ba17a44b4bffcab33165ebdacc0", "BSD-2-Clause"},
      {"b8999bbaf509c08d127678643c515b9ab0836bae", "ISC"},
      {"90dc5c0be029de84e523b9b3922520e79e0e6f08", "CC0-1.0"},
      {"5ac446d35272cc2e4e85e4325b146d0b7ca8f50c", "Unlicense"},
      {"7e3a57978f5c79e5e54c57941a31a666c1f1a33f", "Zlib"},
      {"4c6a2ad0018cd461e9b0fc44e1b340d2c1828b22", "X11"},
      {"540076689e3c02b9227920740463268236185513", "Expat"},
      {"e95b018ef3580986a04669f1b5879592219e2a7a", "Public-Domain"},
      {"06877624ea5c77efe3b7e39b0f909eda6e25a4ec", "EPL-1.0"},
      {"17c91015b7a5e8f8c7615802e14552651f0a6953", "BSL-1.0"},
      {"290f74a348b0e202c3d7b3a9923d46d86e51f6e2", "UPL-1.0"},
      {"6f5f9e0a6362831231c97b329b31f7f0d2b65a52", "WTFPL"},
  };
  for (size_t i = 0; i < sizeof(kMagnets) / sizeof(kMagnets[0]); ++i) {
    if (pb_ljs_strncaseeq(btih40, kMagnets[i].btih, 40))
      return kMagnets[i].spdx_name;
  }
  return NULL;
}

// Validates a single SPDX license identifier token against FSF-approved free
// software licenses (with optional + / -only / -or-later suffixes).
static inline int pb_ljs_is_free_spdx_token(const char *tok, size_t len) {
  while (len > 0 && (*tok == ' ' || *tok == '\t' || *tok == '(')) {
    ++tok;
    --len;
  }
  while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t' ||
                     tok[len - 1] == ')' || tok[len - 1] == ';' ||
                     tok[len - 1] == ',' || tok[len - 1] == '*')) {
    --len;
  }
  if (len == 0)
    return 0;

  static const char *const kFreeSpdx[] = {
      "AGPL-3.0", "AGPL-3.0-only", "AGPL-3.0-or-later", "AGPL-3.0+",
      "GPL-3.0", "GPL-3.0-only", "GPL-3.0-or-later", "GPL-3.0+",
      "GPL-2.0", "GPL-2.0-only", "GPL-2.0-or-later", "GPL-2.0+",
      "LGPL-3.0", "LGPL-3.0-only", "LGPL-3.0-or-later", "LGPL-3.0+",
      "LGPL-2.1", "LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-2.1+",
      "LGPL-2.0", "LGPL-2.0-only", "LGPL-2.0-or-later", "LGPL-2.0+",
      "Apache-2.0", "MIT", "Expat", "MIT-0",
      "BSD-2-Clause", "BSD-3-Clause", "BSD-3-Clause-Clear", "0BSD",
      "ISC", "MPL-2.0", "MPL-2.0-no-copyleft-exception",
      "CC0-1.0", "Unlicense", "Zlib", "BSL-1.0", "UPL-1.0",
      "EPL-2.0", "EPL-1.0", "Artistic-2.0", "X11", "WTFPL",
      "CC-BY-4.0", "CC-BY-SA-4.0", "EUPL-1.2", "NCSA", "PostgreSQL",
      "Python-2.0", "Ruby", "SMLNJ", "W3C", "BlueOak-1.0.0",
  };
  for (size_t i = 0; i < sizeof(kFreeSpdx) / sizeof(kFreeSpdx[0]); ++i) {
    size_t fl = strlen(kFreeSpdx[i]);
    if (fl == len && pb_ljs_strncaseeq(tok, kFreeSpdx[i], fl))
      return 1;
  }
  return 0;
}

// Evaluates an SPDX license expression supporting OR (any branch free) and
// AND (all terms in a branch must be free).
static inline int pb_ljs_eval_spdx_expr(const char *expr, size_t len) {
  if (!expr || len == 0)
    return 0;
  // Split on top-level " OR " first; if any OR-branch is 100% free, return 1.
  size_t start = 0;
  while (start < len) {
    size_t end = start;
    while (end + 4 <= len) {
      if ((expr[end] == ' ' || expr[end] == ')') &&
          pb_ljs_strncaseeq(expr + end + 1, "OR", 2) &&
          (expr[end + 3] == ' ' || expr[end + 3] == '(')) {
        break;
      }
      ++end;
    }
    if (end + 4 > len)
      end = len;

    // Within this OR-branch, split on " AND "; ALL AND-terms must be free.
    int branch_ok = 1;
    int saw_term = 0;
    size_t astart = start;
    while (astart < end) {
      size_t aend = astart;
      while (aend + 5 <= end) {
        if ((expr[aend] == ' ' || expr[aend] == ')') &&
            pb_ljs_strncaseeq(expr + aend + 1, "AND", 3) &&
            (expr[aend + 4] == ' ' || expr[aend + 4] == '(')) {
          break;
        }
        ++aend;
      }
      if (aend + 5 > end)
        aend = end;

      // Strip trailing " WITH <exception>" inside a term if present.
      size_t tlen = aend - astart;
      for (size_t k = 0; k + 6 <= tlen; ++k) {
        if (expr[astart + k] == ' ' &&
            pb_ljs_strncaseeq(expr + astart + k + 1, "WITH ", 5)) {
          tlen = k;
          break;
        }
      }
      if (!pb_ljs_is_free_spdx_token(expr + astart, tlen)) {
        branch_ok = 0;
        break;
      }
      saw_term = 1;
      astart = (aend < end) ? (aend + 4) : end;
    }
    if (saw_term && branch_ok)
      return 1;
    start = (end < len) ? (end + 3) : len;
  }
  return 0;
}

// GNU LibreJS trivial-script heuristic: small, readable, non-obfuscated JS
// that does not use eval/Function/network/dynamic-script injection primitives.
static inline int pb_ljs_is_trivial_script(const char *src, size_t len) {
  if (!src || len == 0)
    return 1;
  if (len > 512u)
    return 0;

  // Reject single-line minified/obfuscated blobs (>220 chars without newline).
  size_t line_run = 0;
  for (size_t i = 0; i < len; ++i) {
    if (src[i] == '\n' || src[i] == '\r')
      line_run = 0;
    else if (++line_run > 220u)
      return 0;
  }

  static const char *const kNonTrivial[] = {
      "eval(", "Function(", "XMLHttpRequest", "fetch(", "WebSocket",
      "sendBeacon", "EventSource", "importScripts", "document.write",
      "createElement(\"script\"", "createElement('script'",
      "innerHTML", "outerHTML", "atob(", "fromCharCode",
      "localStorage", "indexedDB", "navigator.credentials",
      "RTCPeerConnection", "Worker(", "SharedWorker", "serviceWorker",
      "crypto.subtle", "WebAssembly",
  };
  for (size_t i = 0; i < sizeof(kNonTrivial) / sizeof(kNonTrivial[0]); ++i) {
    if (pb_ljs_find_ci(src, len, kNonTrivial[i]) != NULL)
      return 0;
  }
  return 1;
}

// Inspects JavaScript source code and classifies its freedom status per GNU
// LibreJS rules. Optionally writes the detected license label to out_license.
static inline pb_librejs_verdict pb_librejs_check_source(
    const char *src, size_t len, char *out_license, size_t lic_cap) {
  if (out_license && lic_cap > 0)
    out_license[0] = '\0';
  if (!src || len == 0) {
    if (out_license && lic_cap > 0)
      snprintf(out_license, lic_cap, "trivial");
    return PB_LIBREJS_TRIVIAL;
  }

  // Inspect header window (first 4 KiB) for explicit license declarations.
  size_t head_len = len < 4096u ? len : 4096u;

  // 1. GNU LibreJS @license magnet:?xt=urn:btih:<40-hex>
  const char *mag = pb_ljs_find_ci(src, head_len, "magnet:?xt=urn:btih:");
  if (mag) {
    const char *btih = mag + 20;
    if ((size_t)(btih - src) + 40u <= len) {
      const char *name = pb_ljs_lookup_magnet_btih(btih);
      if (name) {
        if (out_license && lic_cap > 0)
          snprintf(out_license, lic_cap, "%s", name);
        return PB_LIBREJS_FREE_MAGNET;
      }
    }
  }

  // 2. SPDX-License-Identifier: <expr>
  const char *spdx = pb_ljs_find_ci(src, head_len, "SPDX-License-Identifier:");
  if (spdx) {
    const char *p = spdx + 24;
    const char *end = src + head_len;
    while (p < end && (*p == ' ' || *p == '\t'))
      ++p;
    const char *eol = p;
    while (eol < end && *eol != '\n' && *eol != '\r') {
      if (eol[0] == '*' && eol + 1 < end && eol[1] == '/')
        break;
      ++eol;
    }
    size_t elen = (size_t)(eol - p);
    while (elen > 0 && (p[elen - 1] == ' ' || p[elen - 1] == '\t'))
      --elen;
    if (pb_ljs_eval_spdx_expr(p, elen)) {
      if (out_license && lic_cap > 0) {
        size_t cp = elen < lic_cap - 1 ? elen : lic_cap - 1;
        memcpy(out_license, p, cp);
        out_license[cp] = '\0';
      }
      return PB_LIBREJS_FREE_SPDX;
    }
    // Explicit SPDX tag naming a NON-FREE / proprietary license is immediately
    // rejected (even if tiny).
    if (out_license && lic_cap > 0)
      snprintf(out_license, lic_cap, "non-free-spdx");
    return PB_LIBREJS_NONFREE;
  }

  // 3. GNU @licstart ... @licend notice block mentioning a free license
  const char *ls = pb_ljs_find_ci(src, head_len, "@licstart");
  if (ls) {
    const char *le = pb_ljs_find_ci(ls, len - (size_t)(ls - src), "@licend");
    if (le && le > ls) {
      size_t blen = (size_t)(le - ls);
      static const char *const kFreePhrases[] = {
          "GNU General Public License",
          "GNU Affero General Public License",
          "GNU Lesser General Public License",
          "Apache License, Version 2.0",
          "Mozilla Public License, v. 2.0",
          "Permission is hereby granted, free of charge",
          "Redistribution and use in source and binary forms",
      };
      for (size_t i = 0; i < sizeof(kFreePhrases) / sizeof(kFreePhrases[0]); ++i) {
        if (pb_ljs_find_ci(ls, blen, kFreePhrases[i]) != NULL) {
          if (out_license && lic_cap > 0)
            snprintf(out_license, lic_cap, "licstart-free");
          return PB_LIBREJS_FREE_LICSTART;
        }
      }
    }
  }

  // 4. Trivial script fallback (short, readable, non-network, non-eval)
  if (pb_ljs_is_trivial_script(src, len)) {
    if (out_license && lic_cap > 0)
      snprintf(out_license, lic_cap, "trivial");
    return PB_LIBREJS_TRIVIAL;
  }

  if (out_license && lic_cap > 0)
    snprintf(out_license, lic_cap, "unlicensed/non-free");
  return PB_LIBREJS_NONFREE;
}

// Returns 1 if a script verdict is permitted under GNU LibreJS enforcement.
static inline int pb_librejs_verdict_is_free(pb_librejs_verdict v) {
  return v != PB_LIBREJS_NONFREE ? 1 : 0;
}

// Returns 1 if a script URL originates from a local/extension/internal scheme
// or a curated FSF/GNU/FOSS free-software host allowed under LibreJS mode.
static inline int pb_librejs_url_known_free(const char *url) {
  if (!url || !url[0]) return 1;
  if (pb_ljs_strncaseeq(url, "about:", 6) ||
      pb_ljs_strncaseeq(url, "chrome-extension://", 19) ||
      pb_ljs_strncaseeq(url, "moz-extension://", 16) ||
      pb_ljs_strncaseeq(url, "pb-ext://", 9) ||
      pb_ljs_strncaseeq(url, "file://", 7) ||
      pb_ljs_strncaseeq(url, "data:", 5) ||
      pb_ljs_strncaseeq(url, "blob:", 5))
    return 1;
  const char *p = strstr(url, "://");
  if (!p) return 0;
  p += 3;
  const char *end = p;
  while (*end && *end != '/' && *end != ':' && *end != '?' && *end != '#')
    ++end;
  size_t hlen = (size_t)(end - p);
  static const char *const kKnownFreeHosts[] = {
      "gnu.org",        "fsf.org",          "savannah.gnu.org",
      "wikipedia.org",  "wikimedia.org",    "wiktionary.org",
      "wikisource.org", "libreplanet.org",  "f-droid.org",
      "debian.org",     "archlinux.org",    "nixos.org",
      "guix.gnu.org",   "kernel.org",       "openstreetmap.org",
      "codeberg.org",   "sr.ht",            "torproject.org",
      "localhost",      "127.0.0.1",        "[::1]",
  };
  for (size_t i = 0; i < sizeof(kKnownFreeHosts) / sizeof(kKnownFreeHosts[0]);
       ++i) {
    size_t klen = strlen(kKnownFreeHosts[i]);
    if (hlen == klen && pb_ljs_strncaseeq(p, kKnownFreeHosts[i], klen))
      return 1;
    if (hlen > klen && p[hlen - klen - 1] == '.' &&
        pb_ljs_strncaseeq(p + hlen - klen, kKnownFreeHosts[i], klen))
      return 1;
  }
  return 0;
}

// Network-level gate for external script requests:
// mode == 0 (Off) or 1 (Audit): never blocks at request time (0).
// mode >= 2 (Enforce Free JS): blocks external scripts not known-free (1).
static inline int pb_librejs_should_block_url(const char *url, int mode) {
  if (mode < 2) return 0;
  return pb_librejs_url_known_free(url) ? 0 : 1;
}

static inline int pb_librejs_should_block_script_url(
    const char *url, const pb_engine_policy *pol) {
  if (!pol) return 0;
  return pb_librejs_should_block_url(url, pol->librejs_mode);
}

#ifdef __cplusplus
}
#endif

#endif // PB_LIBREJS_H
