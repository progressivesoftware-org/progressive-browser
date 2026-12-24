// SPDX-License-Identifier: AGPL-3.0-only
// pb_image_filter.h: pure-C11 3-layer image format & extension blocker
// (URL/data-URI/CDN-query pre-network cancel, HTTP Accept header negotiation,
// and server Content-Type / Content-Disposition response filtering).
#ifndef PB_IMAGE_FILTER_H
#define PB_IMAGE_FILTER_H

#include "pb_engine_capi.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef enum pb_img_req_kind {
  PB_IMG_REQ_IGNORE = 0,
  PB_IMG_REQ_IMAGE = 1,
  PB_IMG_REQ_SUBRESOURCE = 2,
  PB_IMG_REQ_NAVIGATION = 3,
} pb_img_req_kind;

static inline char pb_img_tolower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static inline int pb_img_isalnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9');
}

static inline int pb_img_is_delim(char c) {
  return c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r' ||
         c == '\n';
}

static inline int pb_img_strcaseeq(const char *a, const char *b) {
  if (!a || !b)
    return 0;
  while (*a && *b) {
    if (pb_img_tolower(*a) != pb_img_tolower(*b))
      return 0;
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

static inline int pb_img_strncaseeq(const char *a, const char *b, size_t n) {
  if (!a || !b)
    return 0;
  for (size_t i = 0; i < n; ++i) {
    if (a[i] == '\0' || b[i] == '\0')
      return a[i] == b[i];
    if (pb_img_tolower(a[i]) != pb_img_tolower(b[i]))
      return 0;
  }
  return 1;
}

static inline int pb_image_filter_has_custom_exts(const pb_engine_policy *pol) {
  if (!pol)
    return 0;
  for (const char *p = pol->image_blocked_extensions; *p != '\0'; ++p) {
    if (!pb_img_is_delim(*p) && *p != '.')
      return 1;
  }
  return 0;
}

static inline int pb_image_filter_has_builtin_block(const pb_engine_policy *pol) {
  if (!pol)
    return 0;
  return pol->image_block_webp || pol->image_block_avif ||
         pol->image_block_gif || pol->image_block_svg ||
         pol->image_block_png || pol->image_block_jpeg ||
         pol->image_block_bmp_ico;
}

static inline int pb_image_filter_is_active(const pb_engine_policy *pol) {
  if (!pol)
    return 0;
  return pol->image_block_all || pb_image_filter_has_builtin_block(pol) ||
         pb_image_filter_has_custom_exts(pol);
}

static inline int pb_image_filter_ext_in_custom(const char *ext,
                                                const char *csv) {
  if (!ext || ext[0] == '\0' || !csv || csv[0] == '\0')
    return 0;
  size_t elen = strlen(ext);
  const char *p = csv;
  while (*p != '\0') {
    while (*p != '\0' && pb_img_is_delim(*p))
      ++p;
    if (*p == '.')
      ++p;
    const char *start = p;
    while (*p != '\0' && !pb_img_is_delim(*p))
      ++p;
    size_t tlen = (size_t)(p - start);
    if (tlen == elen && tlen > 0 && pb_img_strncaseeq(start, ext, tlen))
      return 1;
  }
  return 0;
}

static inline int pb_image_filter_is_known_image_ext(const char *ext) {
  if (!ext || ext[0] == '\0')
    return 0;
  static const char *const kKnown[] = {
      "webp", "avif", "avifs", "gif",  "svg",  "svgz", "png",  "apng",
      "jpg",  "jpeg", "jfif",  "pjpeg","pjp",  "bmp",  "dib",  "ico",
      "cur",  "heic", "heif",  "jxl",  "tif",  "tiff", "jp2",  "j2k",
      "qoi",  "tga",  "dds",   "psd",  "xbm",  "xpm",  "pcx",
  };
  for (size_t i = 0; i < sizeof(kKnown) / sizeof(kKnown[0]); ++i) {
    if (pb_img_strcaseeq(ext, kKnown[i]))
      return 1;
  }
  return 0;
}

static inline int pb_image_filter_is_ext_blocked(const char *ext,
                                                 const pb_engine_policy *pol) {
  if (!ext || ext[0] == '\0' || !pol)
    return 0;
  if (pol->image_block_webp && pb_img_strcaseeq(ext, "webp"))
    return 1;
  if (pol->image_block_avif &&
      (pb_img_strcaseeq(ext, "avif") || pb_img_strcaseeq(ext, "avifs")))
    return 1;
  if (pol->image_block_gif && pb_img_strcaseeq(ext, "gif"))
    return 1;
  if (pol->image_block_svg &&
      (pb_img_strcaseeq(ext, "svg") || pb_img_strcaseeq(ext, "svgz")))
    return 1;
  if (pol->image_block_png &&
      (pb_img_strcaseeq(ext, "png") || pb_img_strcaseeq(ext, "apng")))
    return 1;
  if (pol->image_block_jpeg &&
      (pb_img_strcaseeq(ext, "jpg") || pb_img_strcaseeq(ext, "jpeg") ||
       pb_img_strcaseeq(ext, "jfif") || pb_img_strcaseeq(ext, "pjpeg") ||
       pb_img_strcaseeq(ext, "pjp")))
    return 1;
  if (pol->image_block_bmp_ico &&
      (pb_img_strcaseeq(ext, "bmp") || pb_img_strcaseeq(ext, "dib") ||
       pb_img_strcaseeq(ext, "ico") || pb_img_strcaseeq(ext, "cur")))
    return 1;
  if (pb_image_filter_ext_in_custom(ext, pol->image_blocked_extensions))
    return 1;
  // Common alias symmetry for custom extensions (e.g. "tif" <-> "tiff",
  // "jpg" <-> "jpeg", "heic" <-> "heif").
  if (pb_img_strcaseeq(ext, "tiff") &&
      pb_image_filter_ext_in_custom("tif", pol->image_blocked_extensions))
    return 1;
  if (pb_img_strcaseeq(ext, "tif") &&
      pb_image_filter_ext_in_custom("tiff", pol->image_blocked_extensions))
    return 1;
  if (pb_img_strcaseeq(ext, "heif") &&
      pb_image_filter_ext_in_custom("heic", pol->image_blocked_extensions))
    return 1;
  if (pb_img_strcaseeq(ext, "heic") &&
      pb_image_filter_ext_in_custom("heif", pol->image_blocked_extensions))
    return 1;
  if (pb_img_strcaseeq(ext, "jpeg") &&
      pb_image_filter_ext_in_custom("jpg", pol->image_blocked_extensions))
    return 1;
  if (pb_img_strcaseeq(ext, "jpg") &&
      pb_image_filter_ext_in_custom("jpeg", pol->image_blocked_extensions))
    return 1;
  return 0;
}

static inline int pb_image_filter_is_mime_blocked(const char *mime,
                                                  const pb_engine_policy *pol) {
  if (!mime || mime[0] == '\0' || !pol)
    return 0;
  // Skip leading whitespace.
  while (*mime == ' ' || *mime == '\t')
    ++mime;
  if (!pb_img_strncaseeq(mime, "image/", 6))
    return 0;
  if (pol->image_block_all)
    return 1;

  // Copy subtype before any ';' or whitespace, lowercased.
  char sub[64] = "";
  const char *p = mime + 6;
  size_t len = 0;
  while (*p != '\0' && *p != ';' && *p != ',' && *p != ' ' && *p != '\t' &&
         len + 1 < sizeof(sub)) {
    sub[len++] = pb_img_tolower(*p++);
  }
  sub[len] = '\0';
  if (len == 0)
    return 0;

  if (pol->image_block_webp && strcmp(sub, "webp") == 0)
    return 1;
  if (pol->image_block_avif &&
      (strcmp(sub, "avif") == 0 || strcmp(sub, "avif-sequence") == 0))
    return 1;
  if (pol->image_block_gif && strcmp(sub, "gif") == 0)
    return 1;
  if (pol->image_block_svg &&
      (strcmp(sub, "svg+xml") == 0 || strcmp(sub, "svg") == 0))
    return 1;
  if (pol->image_block_png &&
      (strcmp(sub, "png") == 0 || strcmp(sub, "apng") == 0 ||
       strcmp(sub, "x-png") == 0))
    return 1;
  if (pol->image_block_jpeg &&
      (strcmp(sub, "jpeg") == 0 || strcmp(sub, "jpg") == 0 ||
       strcmp(sub, "pjpeg") == 0 || strcmp(sub, "jfif") == 0))
    return 1;
  if (pol->image_block_bmp_ico &&
      (strcmp(sub, "bmp") == 0 || strcmp(sub, "x-ms-bmp") == 0 ||
       strcmp(sub, "x-bmp") == 0 || strcmp(sub, "x-icon") == 0 ||
       strcmp(sub, "vnd.microsoft.icon") == 0 || strcmp(sub, "ico") == 0))
    return 1;

  // Match custom extension list against normalized MIME subtype forms.
  if (pb_image_filter_is_ext_blocked(sub, pol))
    return 1;
  // Strip "+xml" / "+..." suffix (e.g. "svg+xml" -> "svg").
  char base[64] = "";
  snprintf(base, sizeof(base), "%s", sub);
  char *plus = strchr(base, '+');
  if (plus) {
    *plus = '\0';
    if (pb_image_filter_is_ext_blocked(base, pol))
      return 1;
  }
  // Strip "x-" prefix (e.g. "x-tiff" -> "tiff", "x-tga" -> "tga").
  if (strncmp(base, "x-", 2) == 0 && base[2] != '\0') {
    if (pb_image_filter_is_ext_blocked(base + 2, pol))
      return 1;
  }
  if (strcmp(base, "vnd.microsoft.icon") == 0 || strcmp(base, "x-icon") == 0) {
    if (pb_image_filter_is_ext_blocked("ico", pol))
      return 1;
  }
  if (strcmp(base, "vnd.adobe.photoshop") == 0 ||
      strcmp(base, "x-photoshop") == 0) {
    if (pb_image_filter_is_ext_blocked("psd", pol))
      return 1;
  }
  return 0;
}

// Extracts lowercase extension from the last path segment of a URL (or filename),
// ignoring ?query and #fragment, and tolerating CDN variants like ".jpg:large".
static inline int pb_image_filter_extract_path_ext(const char *url, char *out,
                                                   size_t out_cap) {
  if (!url || !out || out_cap < 2)
    return 0;
  out[0] = '\0';

  const char *path_start = url;
  const char *scheme = strstr(url, "://");
  if (scheme) {
    const char *slash = strchr(scheme + 3, '/');
    if (!slash)
      return 0; // Authority-only URL (no path segment).
    path_start = slash + 1;
  }

  const char *path_end = path_start;
  while (*path_end != '\0' && *path_end != '?' && *path_end != '#')
    ++path_end;

  // Locate the final path segment.
  const char *seg = path_start;
  for (const char *p = path_start; p < path_end; ++p) {
    if (*p == '/')
      seg = p + 1;
  }
  if (seg >= path_end)
    return 0;

  // Trim optional CDN variant suffix (e.g. "photo.webp:large" or "a.jpg!orig").
  const char *seg_end = path_end;
  for (const char *p = seg; p < path_end; ++p) {
    if (*p == ':' || *p == '!') {
      seg_end = p;
      break;
    }
  }

  const char *dot = NULL;
  for (const char *p = seg; p < seg_end; ++p) {
    if (*p == '.')
      dot = p;
  }
  if (!dot || dot + 1 >= seg_end)
    return 0;

  size_t elen = (size_t)(seg_end - (dot + 1));
  if (elen == 0 || elen > 16 || elen + 1 > out_cap)
    return 0;
  for (size_t i = 0; i < elen; ++i) {
    char c = dot[1 + i];
    if (!pb_img_isalnum(c))
      return 0;
    out[i] = pb_img_tolower(c);
  }
  out[elen] = '\0';
  return 1;
}

static inline int pb_image_filter_check_query_params(
    const char *url, const pb_engine_policy *pol) {
  if (!url || !pol)
    return 0;
  const char *q = strchr(url, '?');
  if (!q)
    return 0;
  ++q;
  while (*q != '\0' && *q != '#') {
    const char *kstart = q;
    while (*q != '\0' && *q != '=' && *q != '&' && *q != '#')
      ++q;
    size_t klen = (size_t)(q - kstart);
    if (*q != '=') {
      if (*q == '&')
        ++q;
      continue;
    }
    ++q; // skip '='
    const char *vstart = q;
    while (*q != '\0' && *q != '&' && *q != '#')
      ++q;
    size_t vlen = (size_t)(q - vstart);
    if (*q == '&')
      ++q;

    if (klen == 0 || vlen == 0 || klen >= 24 || vlen >= 64)
      continue;

    char key[24] = "";
    for (size_t i = 0; i < klen; ++i)
      key[i] = pb_img_tolower(kstart[i]);
    key[klen] = '\0';

    int is_fmt_key = (strcmp(key, "format") == 0 || strcmp(key, "fm") == 0 ||
                      strcmp(key, "f") == 0 || strcmp(key, "ext") == 0 ||
                      strcmp(key, "output") == 0 || strcmp(key, "type") == 0 ||
                      strcmp(key, "imgformat") == 0);
    int is_auto_key = (strcmp(key, "auto") == 0);
    if (!is_fmt_key && !is_auto_key)
      continue;

    char val[64] = "";
    size_t out_i = 0;
    for (size_t i = 0; i < vlen && out_i + 1 < sizeof(val); ++i) {
      // Decode common %2F and %2C for values like "image%2Fwebp" or "compress%2Cwebp".
      if (vstart[i] == '%' && i + 2 < vlen) {
        if (pb_img_strncaseeq(vstart + i + 1, "2f", 2)) {
          val[out_i++] = '/';
          i += 2;
          continue;
        }
        if (pb_img_strncaseeq(vstart + i + 1, "2c", 2)) {
          val[out_i++] = ',';
          i += 2;
          continue;
        }
        if (pb_img_strncaseeq(vstart + i + 1, "2b", 2)) {
          val[out_i++] = '+';
          i += 2;
          continue;
        }
      }
      val[out_i++] = pb_img_tolower(vstart[i]);
    }
    val[out_i] = '\0';

    if (is_auto_key) {
      // Split comma-separated tokens (e.g. auto=compress,webp).
      char *tok = val;
      while (*tok != '\0') {
        char *comma = strchr(tok, ',');
        if (comma)
          *comma = '\0';
        if (pb_image_filter_is_ext_blocked(tok, pol))
          return 1;
        if (!comma)
          break;
        tok = comma + 1;
      }
    } else {
      const char *v = (val[0] == '.') ? (val + 1) : val;
      if (strncmp(v, "image/", 6) == 0) {
        if (pb_image_filter_is_mime_blocked(v, pol))
          return 1;
      } else if (pb_image_filter_is_ext_blocked(v, pol)) {
        return 1;
      }
    }
  }
  return 0;
}

static inline int pb_image_filter_should_block_url(
    const char *url, pb_img_req_kind kind, const pb_engine_policy *pol) {
  if (!url || url[0] == '\0' || kind == PB_IMG_REQ_IGNORE ||
      !pb_image_filter_is_active(pol))
    return 0;

  // Never interfere with internal browser schemes.
  if (pb_img_strncaseeq(url, "about:", 6) ||
      pb_img_strncaseeq(url, "chrome:", 7) ||
      pb_img_strncaseeq(url, "devtools:", 9) ||
      pb_img_strncaseeq(url, "javascript:", 11))
    return 0;

  // 1. data:image/<subtype> URIs (inline base64 / UTF-8 images).
  if (pb_img_strncaseeq(url, "data:", 5)) {
    const char *mime_start = url + 5;
    if (pb_img_strncaseeq(mime_start, "image/", 6)) {
      if (pol->image_block_all)
        return 1;
      return pb_image_filter_is_mime_blocked(mime_start, pol);
    }
    return 0;
  }

  // 2. Master "Block all images" switch.
  if (pol->image_block_all) {
    if (kind == PB_IMG_REQ_IMAGE)
      return 1;
    char ext[32] = "";
    if (pb_image_filter_extract_path_ext(url, ext, sizeof(ext)) &&
        (pb_image_filter_is_known_image_ext(ext) ||
         pb_image_filter_ext_in_custom(ext, pol->image_blocked_extensions)))
      return 1;
    return 0;
  }

  // 3. URL path file extension check.
  char ext[32] = "";
  if (pb_image_filter_extract_path_ext(url, ext, sizeof(ext)) &&
      pb_image_filter_is_ext_blocked(ext, pol))
    return 1;

  // 4. CDN image format query parameter check (only for image/subresource requests).
  if ((kind == PB_IMG_REQ_IMAGE || kind == PB_IMG_REQ_SUBRESOURCE) &&
      pb_image_filter_check_query_params(url, pol))
    return 1;

  return 0;
}

static inline int pb_image_filter_extract_disposition_ext(const char *disp,
                                                          char *out,
                                                          size_t out_cap) {
  if (!disp || !out || out_cap < 2)
    return 0;
  out[0] = '\0';
  // Case-insensitive search for "filename=" inside Content-Disposition.
  const char *p = disp;
  while (*p != '\0') {
    if (pb_img_strncaseeq(p, "filename=", 9)) {
      p += 9;
      while (*p == ' ' || *p == '\t')
        ++p;
      char quote = 0;
      if (*p == '"' || *p == '\'')
        quote = *p++;
      char fname[256] = "";
      size_t n = 0;
      while (*p != '\0' && n + 1 < sizeof(fname)) {
        if (quote && *p == quote)
          break;
        if (!quote && (*p == ';' || *p == ' ' || *p == '\t'))
          break;
        fname[n++] = *p++;
      }
      fname[n] = '\0';
      return pb_image_filter_extract_path_ext(fname, out, out_cap);
    }
    ++p;
  }
  return 0;
}

static inline int pb_image_filter_should_block_response(
    const char *mime, const char *content_disposition, pb_img_req_kind kind,
    const pb_engine_policy *pol) {
  if (kind == PB_IMG_REQ_IGNORE || !pb_image_filter_is_active(pol))
    return 0;
  if (mime && pb_image_filter_is_mime_blocked(mime, pol))
    return 1;
  if (content_disposition && content_disposition[0] != '\0') {
    int plausible = (kind == PB_IMG_REQ_IMAGE) ||
                    (mime && (pb_img_strncaseeq(mime, "image/", 6) ||
                              pb_img_strncaseeq(mime, "application/octet-stream", 24)));
    if (plausible) {
      char ext[32] = "";
      if (pb_image_filter_extract_disposition_ext(content_disposition, ext,
                                                  sizeof(ext))) {
        if (pol->image_block_all && pb_image_filter_is_known_image_ext(ext))
          return 1;
        if (pb_image_filter_is_ext_blocked(ext, pol))
          return 1;
      }
    }
  }
  return 0;
}

// Rewrites outgoing HTTP Accept header for image requests so content-negotiating
// CDNs (Cloudflare, Imgix, Wikipedia, Reddit) serve an allowed fallback format.
// Returns 1 if out was populated and should replace the Accept header.
static inline int pb_image_filter_build_accept(const pb_engine_policy *pol,
                                               char *out, size_t out_cap) {
  if (!pol || !out || out_cap < 32)
    return 0;
  if (pol->image_block_all || !pol->image_filter_strip_accept ||
      !pb_image_filter_has_builtin_block(pol))
    return 0;

  out[0] = '\0';
  size_t pos = 0;
  const char *tokens[7];
  size_t count = 0;
  if (!pol->image_block_avif)
    tokens[count++] = "image/avif";
  if (!pol->image_block_webp)
    tokens[count++] = "image/webp";
  if (!pol->image_block_png)
    tokens[count++] = "image/apng,image/png";
  if (!pol->image_block_svg)
    tokens[count++] = "image/svg+xml";
  if (!pol->image_block_jpeg)
    tokens[count++] = "image/jpeg";
  if (!pol->image_block_gif)
    tokens[count++] = "image/gif";
  if (!pol->image_block_bmp_ico)
    tokens[count++] = "image/bmp,image/x-icon";

  for (size_t i = 0; i < count; ++i) {
    int w = snprintf(out + pos, out_cap - pos, "%s%s", i > 0 ? "," : "",
                     tokens[i]);
    if (w < 0 || (size_t)w >= out_cap - pos)
      break;
    pos += (size_t)w;
  }
  snprintf(out + pos, out_cap - pos, "%s*/*;q=0.1", pos > 0 ? "," : "");
  return 1;
}

#endif // PB_IMAGE_FILTER_H
