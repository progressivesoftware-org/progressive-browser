// SPDX-License-Identifier: AGPL-3.0-only
// pb_zip.h: pure-C11 RFC 1951 DEFLATE decompressor and ZIP/XPI extractor for
// Firefox WebExtension packages (.xpi) and unpacked extension directories.
// Zero external library dependencies (no zlib/libzip required).
#ifndef PB_ZIP_H
#define PB_ZIP_H

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PB_ZIP_MAX_ENTRY_BYTES (32u * 1024u * 1024u)
#define PB_ZIP_MAX_TOTAL_BYTES (96u * 1024u * 1024u)
#define PB_ZIP_MAX_ENTRIES 8192

static inline uint16_t pb_zip_u16(const uint8_t *p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t pb_zip_u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

// ---- RFC 1951 DEFLATE Inflate ----------------------------------------------

typedef struct pb_inf_bits {
  const uint8_t *src;
  size_t size;
  size_t pos;
  uint32_t bitbuf;
  int bitcnt;
} pb_inf_bits;

typedef struct pb_inf_huff {
  uint16_t count[16];
  uint16_t symbol[288];
} pb_inf_huff;

static inline int pb_inf_need_bits(pb_inf_bits *b, int n) {
  while (b->bitcnt < n) {
    if (b->pos >= b->size)
      return 0;
    b->bitbuf |= ((uint32_t)b->src[b->pos++]) << b->bitcnt;
    b->bitcnt += 8;
  }
  return 1;
}

static inline int pb_inf_read_bits(pb_inf_bits *b, int n, uint32_t *out) {
  if (n == 0) {
    *out = 0;
    return 1;
  }
  if (!pb_inf_need_bits(b, n))
    return 0;
  *out = b->bitbuf & ((1u << n) - 1u);
  b->bitbuf >>= n;
  b->bitcnt -= n;
  return 1;
}

static inline int pb_inf_build_huff(pb_inf_huff *h, const uint8_t *lengths,
                                    int num_syms) {
  uint16_t offs[16];
  memset(h->count, 0, sizeof(h->count));
  for (int i = 0; i < num_syms; ++i) {
    if (lengths[i] > 15)
      return 0;
    h->count[lengths[i]]++;
  }
  if (h->count[0] == num_syms)
    return 1;
  int left = 1;
  for (int len = 1; len <= 15; ++len) {
    left <<= 1;
    left -= h->count[len];
    if (left < 0)
      return 0;
  }
  offs[1] = 0;
  for (int len = 1; len < 15; ++len)
    offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
  for (int sym = 0; sym < num_syms; ++sym) {
    if (lengths[sym] != 0)
      h->symbol[offs[lengths[sym]]++] = (uint16_t)sym;
  }
  return 1;
}

static inline int pb_inf_decode_sym(pb_inf_bits *b, const pb_inf_huff *h,
                                    int *out_sym) {
  int code = 0;
  int first = 0;
  int index = 0;
  for (int len = 1; len <= 15; ++len) {
    uint32_t bit = 0;
    if (!pb_inf_read_bits(b, 1, &bit))
      return 0;
    code |= (int)bit;
    int count = h->count[len];
    if (code - count < first) {
      *out_sym = h->symbol[index + (code - first)];
      return 1;
    }
    index += count;
    first += count;
    first <<= 1;
    code <<= 1;
  }
  return 0;
}

static inline int pb_inf_decode_codes(pb_inf_bits *b,
                                      const pb_inf_huff *lencode,
                                      const pb_inf_huff *distcode,
                                      uint8_t *out, size_t out_cap,
                                      size_t *out_len) {
  static const uint16_t kLenBase[29] = {
      3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t kLenExtra[29] = {
      0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t kDistBase[30] = {
      1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
      33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
      1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  static const uint8_t kDistExtra[30] = {
      0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

  for (;;) {
    int sym = 0;
    if (!pb_inf_decode_sym(b, lencode, &sym))
      return 0;
    if (sym < 256) {
      if (*out_len >= out_cap)
        return 0;
      out[(*out_len)++] = (uint8_t)sym;
    } else if (sym == 256) {
      return 1;
    } else {
      sym -= 257;
      if (sym < 0 || sym >= 29)
        return 0;
      uint32_t extra = 0;
      if (!pb_inf_read_bits(b, kLenExtra[sym], &extra))
        return 0;
      size_t len = (size_t)kLenBase[sym] + (size_t)extra;

      int dsym = 0;
      if (!pb_inf_decode_sym(b, distcode, &dsym) || dsym < 0 || dsym >= 30)
        return 0;
      uint32_t dextra = 0;
      if (!pb_inf_read_bits(b, kDistExtra[dsym], &dextra))
        return 0;
      size_t dist = (size_t)kDistBase[dsym] + (size_t)dextra;
      if (dist == 0 || dist > *out_len || *out_len + len > out_cap)
        return 0;
      for (size_t i = 0; i < len; ++i) {
        out[*out_len] = out[*out_len - dist];
        (*out_len)++;
      }
    }
  }
}

static inline int pb_inflate_raw(const uint8_t *src, size_t src_len,
                                 uint8_t *dst, size_t dst_cap,
                                 size_t *out_len) {
  pb_inf_bits b = {src, src_len, 0, 0, 0};
  size_t produced = 0;
  uint32_t bfinal = 0;

  do {
    uint32_t btype = 0;
    if (!pb_inf_read_bits(&b, 1, &bfinal) || !pb_inf_read_bits(&b, 2, &btype))
      return 0;
    if (btype == 0) {
      // Stored uncompressed block: discard partial byte.
      b.bitbuf = 0;
      b.bitcnt = 0;
      if (b.pos + 4 > b.size)
        return 0;
      uint16_t len = pb_zip_u16(b.src + b.pos);
      uint16_t nlen = pb_zip_u16(b.src + b.pos + 2);
      b.pos += 4;
      if ((uint16_t)(len ^ 0xFFFFu) != nlen)
        return 0;
      if (b.pos + len > b.size || produced + len > dst_cap)
        return 0;
      memcpy(dst + produced, b.src + b.pos, len);
      b.pos += len;
      produced += len;
    } else if (btype == 1) {
      // Fixed Huffman codes (RFC 1951 §3.2.6).
      uint8_t lengths[288];
      for (int i = 0; i <= 143; ++i) lengths[i] = 8;
      for (int i = 144; i <= 255; ++i) lengths[i] = 9;
      for (int i = 256; i <= 279; ++i) lengths[i] = 7;
      for (int i = 280; i <= 287; ++i) lengths[i] = 8;
      pb_inf_huff lencode, distcode;
      if (!pb_inf_build_huff(&lencode, lengths, 288))
        return 0;
      for (int i = 0; i < 30; ++i) lengths[i] = 5;
      if (!pb_inf_build_huff(&distcode, lengths, 30))
        return 0;
      if (!pb_inf_decode_codes(&b, &lencode, &distcode, dst, dst_cap, &produced))
        return 0;
    } else if (btype == 2) {
      // Dynamic Huffman codes (RFC 1951 §3.2.7).
      static const uint8_t kOrder[19] = {
          16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      uint32_t hlit_r = 0, hdist_r = 0, hclen_r = 0;
      if (!pb_inf_read_bits(&b, 5, &hlit_r) ||
          !pb_inf_read_bits(&b, 5, &hdist_r) ||
          !pb_inf_read_bits(&b, 4, &hclen_r))
        return 0;
      int nlen = (int)hlit_r + 257;
      int ndist = (int)hdist_r + 1;
      int ncode = (int)hclen_r + 4;
      if (nlen > 286 || ndist > 30)
        return 0;
      uint8_t lengths[320];
      memset(lengths, 0, sizeof(lengths));
      for (int i = 0; i < ncode; ++i) {
        uint32_t v = 0;
        if (!pb_inf_read_bits(&b, 3, &v))
          return 0;
        lengths[kOrder[i]] = (uint8_t)v;
      }
      pb_inf_huff codehuff;
      if (!pb_inf_build_huff(&codehuff, lengths, 19))
        return 0;
      int idx = 0;
      int total = nlen + ndist;
      while (idx < total) {
        int sym = 0;
        if (!pb_inf_decode_sym(&b, &codehuff, &sym))
          return 0;
        if (sym < 16) {
          lengths[idx++] = (uint8_t)sym;
        } else {
          uint8_t repeat_val = 0;
          uint32_t rep_extra = 0;
          int rep = 0;
          if (sym == 16) {
            if (idx == 0 || !pb_inf_read_bits(&b, 2, &rep_extra))
              return 0;
            repeat_val = lengths[idx - 1];
            rep = 3 + (int)rep_extra;
          } else if (sym == 17) {
            if (!pb_inf_read_bits(&b, 3, &rep_extra))
              return 0;
            rep = 3 + (int)rep_extra;
          } else if (sym == 18) {
            if (!pb_inf_read_bits(&b, 7, &rep_extra))
              return 0;
            rep = 11 + (int)rep_extra;
          } else {
            return 0;
          }
          if (idx + rep > total)
            return 0;
          while (rep-- > 0)
            lengths[idx++] = repeat_val;
        }
      }
      if (lengths[256] == 0)
        return 0;
      pb_inf_huff lencode, distcode;
      if (!pb_inf_build_huff(&lencode, lengths, nlen) ||
          !pb_inf_build_huff(&distcode, lengths + nlen, ndist))
        return 0;
      if (!pb_inf_decode_codes(&b, &lencode, &distcode, dst, dst_cap, &produced))
        return 0;
    } else {
      return 0;
    }
  } while (!bfinal);

  if (out_len)
    *out_len = produced;
  return 1;
}

// ---- Filesystem helpers & ZIP/XPI safe extraction --------------------------

static inline int pb_zip_mkdir_p(const char *path) {
  char tmp[PATH_MAX];
  size_t len = strlen(path);
  if (len == 0 || len >= sizeof(tmp))
    return 0;
  memcpy(tmp, path, len + 1);
  for (char *p = tmp + 1; *p; ++p) {
    if (*p == '/') {
      *p = '\0';
      if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
        return 0;
      *p = '/';
    }
  }
  if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
    return 0;
  return 1;
}

static inline int pb_zip_is_safe_relpath(const char *rel) {
  if (!rel || rel[0] == '\0' || rel[0] == '/' || rel[0] == '\\')
    return 0;
  const char *p = rel;
  while (*p) {
    if ((unsigned char)*p < 0x20 || *p == '\\')
      return 0;
    // Reject ".." path components.
    if (p[0] == '.' && p[1] == '.' &&
        (p == rel || p[-1] == '/') &&
        (p[2] == '\0' || p[2] == '/'))
      return 0;
    ++p;
  }
  return 1;
}

static inline int pb_zip_extract_to_dir(const char *zip_path,
                                        const char *dst_dir, char *err_buf,
                                        size_t err_cap) {
  if (err_buf && err_cap > 0)
    err_buf[0] = '\0';
  FILE *f = fopen(zip_path, "rb");
  if (!f) {
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Cannot open .xpi archive: %s", zip_path);
    return 0;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return 0;
  }
  long fsz = ftell(f);
  if (fsz < 22 || (size_t)fsz > PB_ZIP_MAX_TOTAL_BYTES) {
    fclose(f);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Invalid or oversized .xpi archive");
    return 0;
  }
  rewind(f);
  size_t zip_size = (size_t)fsz;
  uint8_t *buf = (uint8_t *)malloc(zip_size);
  if (!buf) {
    fclose(f);
    return 0;
  }
  if (fread(buf, 1, zip_size, f) != zip_size) {
    free(buf);
    fclose(f);
    return 0;
  }
  fclose(f);

  // Locate End of Central Directory (EOCD: 0x06054b50).
  size_t search_min = zip_size > 65557 ? (zip_size - 65557) : 0;
  size_t eocd_pos = 0;
  int found_eocd = 0;
  for (size_t pos = zip_size - 22;; --pos) {
    if (pb_zip_u32(buf + pos) == 0x06054b50u) {
      eocd_pos = pos;
      found_eocd = 1;
      break;
    }
    if (pos == search_min)
      break;
  }
  if (!found_eocd) {
    free(buf);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Not a valid ZIP/XPI archive (missing EOCD)");
    return 0;
  }

  uint16_t num_entries = pb_zip_u16(buf + eocd_pos + 10);
  uint32_t cd_size = pb_zip_u32(buf + eocd_pos + 12);
  uint32_t cd_off = pb_zip_u32(buf + eocd_pos + 16);
  if (num_entries == 0 || num_entries > PB_ZIP_MAX_ENTRIES ||
      (size_t)cd_off + (size_t)cd_size > zip_size) {
    free(buf);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Corrupt .xpi central directory");
    return 0;
  }

  if (!pb_zip_mkdir_p(dst_dir)) {
    free(buf);
    if (err_buf && err_cap > 0)
      snprintf(err_buf, err_cap, "Failed to create extension directory");
    return 0;
  }

  size_t pos = cd_off;
  size_t total_unpacked = 0;
  for (uint16_t i = 0; i < num_entries; ++i) {
    if (pos + 46 > zip_size || pb_zip_u32(buf + pos) != 0x02014b50u) {
      free(buf);
      if (err_buf && err_cap > 0)
        snprintf(err_buf, err_cap, "Corrupt .xpi entry header #%u", i);
      return 0;
    }
    uint16_t method = pb_zip_u16(buf + pos + 10);
    uint32_t comp_size = pb_zip_u32(buf + pos + 20);
    uint32_t uncomp_size = pb_zip_u32(buf + pos + 24);
    uint16_t name_len = pb_zip_u16(buf + pos + 28);
    uint16_t extra_len = pb_zip_u16(buf + pos + 30);
    uint16_t comment_len = pb_zip_u16(buf + pos + 32);
    uint32_t local_off = pb_zip_u32(buf + pos + 42);
    if (pos + 46 + name_len + extra_len + comment_len > zip_size) {
      free(buf);
      return 0;
    }

    char rel[PATH_MAX];
    if (name_len == 0 || name_len >= sizeof(rel)) {
      free(buf);
      return 0;
    }
    memcpy(rel, buf + pos + 46, name_len);
    rel[name_len] = '\0';
    pos += 46 + name_len + extra_len + comment_len;

    if (!pb_zip_is_safe_relpath(rel)) {
      free(buf);
      if (err_buf && err_cap > 0)
        snprintf(err_buf, err_cap, "Unsafe path in .xpi archive rejected: %s",
                 rel);
      return 0;
    }

    char out_path[PATH_MAX];
    int wn = snprintf(out_path, sizeof(out_path), "%s/%s", dst_dir, rel);
    if (wn <= 0 || (size_t)wn >= sizeof(out_path)) {
      free(buf);
      return 0;
    }

    // Directory entry.
    if (rel[name_len - 1] == '/') {
      pb_zip_mkdir_p(out_path);
      continue;
    }

    if (uncomp_size > PB_ZIP_MAX_ENTRY_BYTES ||
        total_unpacked + uncomp_size > PB_ZIP_MAX_TOTAL_BYTES) {
      free(buf);
      if (err_buf && err_cap > 0)
        snprintf(err_buf, err_cap, "Archive exceeds safe extraction limit");
      return 0;
    }

    // Parse Local File Header (0x04034b50) to find compressed payload offset.
    if ((size_t)local_off + 30 > zip_size ||
        pb_zip_u32(buf + local_off) != 0x04034b50u) {
      free(buf);
      return 0;
    }
    uint16_t l_name_len = pb_zip_u16(buf + local_off + 26);
    uint16_t l_extra_len = pb_zip_u16(buf + local_off + 28);
    size_t data_off = (size_t)local_off + 30 + l_name_len + l_extra_len;
    if (data_off + comp_size > zip_size) {
      free(buf);
      return 0;
    }

    // Ensure parent directory exists.
    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", out_path);
    char *slash = strrchr(parent, '/');
    if (slash) {
      *slash = '\0';
      pb_zip_mkdir_p(parent);
    }

    uint8_t *unpacked = NULL;
    const uint8_t *write_ptr = NULL;
    size_t write_len = 0;

    if (method == 0) {
      // Stored
      write_ptr = buf + data_off;
      write_len = uncomp_size;
      if (comp_size < uncomp_size) {
        free(buf);
        return 0;
      }
    } else if (method == 8) {
      // Deflate
      unpacked = (uint8_t *)malloc(uncomp_size > 0 ? uncomp_size : 1);
      if (!unpacked) {
        free(buf);
        return 0;
      }
      size_t got = 0;
      if (!pb_inflate_raw(buf + data_off, comp_size, unpacked, uncomp_size,
                          &got)) {
        free(unpacked);
        free(buf);
        if (err_buf && err_cap > 0)
          snprintf(err_buf, err_cap, "DEFLATE decompression failed for %s", rel);
        return 0;
      }
      write_ptr = unpacked;
      write_len = got;
    } else {
      free(buf);
      if (err_buf && err_cap > 0)
        snprintf(err_buf, err_cap, "Unsupported ZIP compression method %u",
                 method);
      return 0;
    }

    FILE *of = fopen(out_path, "wb");
    if (!of) {
      free(unpacked);
      free(buf);
      if (err_buf && err_cap > 0)
        snprintf(err_buf, err_cap, "Cannot write extracted file: %s", rel);
      return 0;
    }
    if (write_len > 0 && fwrite(write_ptr, 1, write_len, of) != write_len) {
      fclose(of);
      free(unpacked);
      free(buf);
      return 0;
    }
    fclose(of);
    free(unpacked);
    total_unpacked += write_len;
  }

  free(buf);
  return 1;
}

static inline int pb_zip_copy_dir_recursive(const char *src_dir,
                                            const char *dst_dir, int depth) {
  if (depth > 16)
    return 0;
  if (!pb_zip_mkdir_p(dst_dir))
    return 0;
  DIR *d = opendir(src_dir);
  if (!d)
    return 0;
  struct dirent *ent = NULL;
  while ((ent = readdir(d)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
      continue;
    char sp[PATH_MAX], dp[PATH_MAX];
    if (snprintf(sp, sizeof(sp), "%s/%s", src_dir, ent->d_name) >=
            (int)sizeof(sp) ||
        snprintf(dp, sizeof(dp), "%s/%s", dst_dir, ent->d_name) >=
            (int)sizeof(dp))
      continue;
    struct stat st;
    if (lstat(sp, &st) != 0)
      continue;
    if (S_ISDIR(st.st_mode)) {
      if (!pb_zip_copy_dir_recursive(sp, dp, depth + 1)) {
        closedir(d);
        return 0;
      }
    } else if (S_ISREG(st.st_mode)) {
      FILE *in = fopen(sp, "rb");
      FILE *out = fopen(dp, "wb");
      if (!in || !out) {
        if (in) fclose(in);
        if (out) fclose(out);
        closedir(d);
        return 0;
      }
      uint8_t chunk[16384];
      size_t n = 0;
      while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0) {
        if (fwrite(chunk, 1, n, out) != n) {
          fclose(in);
          fclose(out);
          closedir(d);
          return 0;
        }
      }
      fclose(in);
      fclose(out);
    }
  }
  closedir(d);
  return 1;
}

static inline void pb_zip_remove_dir_recursive(const char *dir_path,
                                               int depth) {
  if (!dir_path || dir_path[0] == '\0' || depth > 16)
    return;
  DIR *d = opendir(dir_path);
  if (!d)
    return;
  struct dirent *ent = NULL;
  while ((ent = readdir(d)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
      continue;
    char p[PATH_MAX];
    if (snprintf(p, sizeof(p), "%s/%s", dir_path, ent->d_name) >=
        (int)sizeof(p))
      continue;
    struct stat st;
    if (lstat(p, &st) != 0)
      continue;
    if (S_ISDIR(st.st_mode))
      pb_zip_remove_dir_recursive(p, depth + 1);
    else
      unlink(p);
  }
  closedir(d);
  rmdir(dir_path);
}

// ---- Pure-C11 Base64 encode/decode (for StreamFilter ArrayBuffer IPC) ------

static inline char *pb_base64_encode(const uint8_t *src, size_t len,
                                     size_t *out_len) {
  static const char kB64[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t olen = ((len + 2u) / 3u) * 4u;
  char *out = (char *)malloc(olen + 1u);
  if (!out)
    return NULL;
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3u) {
    uint32_t v = ((uint32_t)src[i]) << 16;
    if (i + 1u < len)
      v |= ((uint32_t)src[i + 1u]) << 8;
    if (i + 2u < len)
      v |= (uint32_t)src[i + 2u];
    out[o++] = kB64[(v >> 18) & 0x3Fu];
    out[o++] = kB64[(v >> 12) & 0x3Fu];
    out[o++] = (i + 1u < len) ? kB64[(v >> 6) & 0x3Fu] : '=';
    out[o++] = (i + 2u < len) ? kB64[v & 0x3Fu] : '=';
  }
  out[o] = '\0';
  if (out_len)
    *out_len = o;
  return out;
}

static inline int pb_b64_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
  if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

static inline uint8_t *pb_base64_decode(const char *b64, size_t len,
                                        size_t *out_len) {
  if (!b64)
    return NULL;
  uint8_t *out = (uint8_t *)malloc((len * 3u) / 4u + 4u);
  if (!out)
    return NULL;
  size_t o = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)b64[i];
    if (ch == '=')
      break;
    int v = pb_b64_val(ch);
    if (v < 0)
      continue;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[o++] = (uint8_t)((acc >> bits) & 0xFFu);
    }
  }
  if (out_len)
    *out_len = o;
  return out;
}

// ---- Pure-C11 PNG-to-RGBA8888 Decoder (reusing pb_zip_inflate) -------------
// Supports standard non-interlaced PNG icons (RGB, RGBA, Gray, Gray+Alpha,
// 1/2/4/8-bit Indexed PLTE + tRNS) up to 256x256 for Firefox add-on icons.

static inline uint32_t pb_png_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint8_t pb_png_paeth(uint8_t a, uint8_t b, uint8_t c) {
  int p = (int)a + (int)b - (int)c;
  int pa = p - (int)a; if (pa < 0) pa = -pa;
  int pb = p - (int)b; if (pb < 0) pb = -pb;
  int pc = p - (int)c; if (pc < 0) pc = -pc;
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

static inline int pb_png_decode_rgba(const uint8_t *png, size_t len,
                                     uint8_t **out_rgba, int *out_w,
                                     int *out_h) {
  static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (!png || len < 33u || memcmp(png, kSig, 8) != 0 || !out_rgba ||
      !out_w || !out_h)
    return 0;

  uint32_t w = 0, h = 0;
  uint8_t depth = 0, ctype = 0, interlace = 0;
  int got_ihdr = 0;
  uint8_t plte[768];
  int plte_entries = 0;
  uint8_t trns[256];
  memset(trns, 255, sizeof(trns));
  int has_trns_rgb = 0;
  uint16_t trns_r = 0, trns_g = 0, trns_b = 0;

  uint8_t *idat = NULL;
  size_t idat_len = 0, idat_cap = 0;

  size_t pos = 8u;
  while (pos + 12u <= len) {
    uint32_t clen = pb_png_be32(png + pos);
    const uint8_t *tag = png + pos + 4u;
    if (pos + 12u + (size_t)clen > len)
      break;
    const uint8_t *cdata = png + pos + 8u;
    if (memcmp(tag, "IHDR", 4) == 0 && clen >= 13u) {
      w = pb_png_be32(cdata);
      h = pb_png_be32(cdata + 4u);
      depth = cdata[8];
      ctype = cdata[9];
      interlace = cdata[12];
      got_ihdr = 1;
    } else if (memcmp(tag, "PLTE", 4) == 0) {
      plte_entries = (int)(clen / 3u);
      if (plte_entries > 256)
        plte_entries = 256;
      memcpy(plte, cdata, (size_t)plte_entries * 3u);
    } else if (memcmp(tag, "tRNS", 4) == 0) {
      if (ctype == 3) {
        size_t n = clen < 256u ? clen : 256u;
        memcpy(trns, cdata, n);
      } else if (ctype == 2 && clen >= 6u) {
        has_trns_rgb = 1;
        trns_r = (uint16_t)((cdata[0] << 8) | cdata[1]);
        trns_g = (uint16_t)((cdata[2] << 8) | cdata[3]);
        trns_b = (uint16_t)((cdata[4] << 8) | cdata[5]);
      } else if (ctype == 0 && clen >= 2u) {
        has_trns_rgb = 1;
        trns_r = (uint16_t)((cdata[0] << 8) | cdata[1]);
      }
    } else if (memcmp(tag, "IDAT", 4) == 0 && clen > 0u) {
      if (idat_len + clen > 4u * 1024u * 1024u) {
        free(idat);
        return 0;
      }
      if (idat_len + clen > idat_cap) {
        size_t nc = idat_cap ? idat_cap * 2u : 4096u;
        while (nc < idat_len + clen)
          nc *= 2u;
        uint8_t *nb = (uint8_t *)realloc(idat, nc);
        if (!nb) {
          free(idat);
          return 0;
        }
        idat = nb;
        idat_cap = nc;
      }
      memcpy(idat + idat_len, cdata, clen);
      idat_len += clen;
    } else if (memcmp(tag, "IEND", 4) == 0) {
      break;
    }
    pos += 12u + (size_t)clen;
  }

  if (!got_ihdr || w == 0u || h == 0u || w > 256u || h > 256u ||
      interlace != 0u || !idat || idat_len < 6u) {
    free(idat);
    return 0;
  }
  // Check zlib header (CM=8 deflate, no preset dictionary FDICT).
  if ((idat[0] & 0x0Fu) != 8u || (idat[1] & 0x20u) != 0u) {
    free(idat);
    return 0;
  }

  size_t bpp = 0;
  size_t raw_stride = 0;
  if (ctype == 6 && depth == 8) {
    bpp = 4u; raw_stride = (size_t)w * 4u;
  } else if (ctype == 2 && depth == 8) {
    bpp = 3u; raw_stride = (size_t)w * 3u;
  } else if (ctype == 4 && depth == 8) {
    bpp = 2u; raw_stride = (size_t)w * 2u;
  } else if (ctype == 0 && depth == 8) {
    bpp = 1u; raw_stride = (size_t)w;
  } else if (ctype == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) {
    bpp = 1u; raw_stride = ((size_t)w * (size_t)depth + 7u) / 8u;
  } else {
    free(idat);
    return 0;
  }

  size_t raw_total = (size_t)h * (1u + raw_stride);
  uint8_t *raw = (uint8_t *)malloc(raw_total);
  if (!raw) {
    free(idat);
    return 0;
  }
  size_t inf_len = 0;
  int inf_ok = pb_inflate_raw(idat + 2u, idat_len - 2u, raw, raw_total, &inf_len);
  free(idat);
  if (!inf_ok || inf_len < raw_total) {
    free(raw);
    return 0;
  }

  // Unfilter scanlines in place.
  uint8_t *prev_row = NULL;
  for (uint32_t y = 0; y < h; ++y) {
    uint8_t *row_hdr = raw + (size_t)y * (1u + raw_stride);
    uint8_t ftype = row_hdr[0];
    uint8_t *cur = row_hdr + 1u;
    for (size_t x = 0; x < raw_stride; ++x) {
      uint8_t a = (x >= bpp) ? cur[x - bpp] : 0u;
      uint8_t b = prev_row ? prev_row[x] : 0u;
      uint8_t c = (prev_row && x >= bpp) ? prev_row[x - bpp] : 0u;
      if (ftype == 1u)
        cur[x] = (uint8_t)(cur[x] + a);
      else if (ftype == 2u)
        cur[x] = (uint8_t)(cur[x] + b);
      else if (ftype == 3u)
        cur[x] = (uint8_t)(cur[x] + (((int)a + (int)b) >> 1));
      else if (ftype == 4u)
        cur[x] = (uint8_t)(cur[x] + pb_png_paeth(a, b, c));
    }
    prev_row = cur;
  }

  uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
  if (!rgba) {
    free(raw);
    return 0;
  }
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t *src = raw + (size_t)y * (1u + raw_stride) + 1u;
    uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
    for (uint32_t x = 0; x < w; ++x) {
      uint8_t r = 0, g = 0, b = 0, a = 255;
      if (ctype == 6) {
        r = src[x * 4u]; g = src[x * 4u + 1u]; b = src[x * 4u + 2u]; a = src[x * 4u + 3u];
      } else if (ctype == 2) {
        r = src[x * 3u]; g = src[x * 3u + 1u]; b = src[x * 3u + 2u];
        if (has_trns_rgb && r == trns_r && g == trns_g && b == trns_b) a = 0;
      } else if (ctype == 4) {
        r = g = b = src[x * 2u]; a = src[x * 2u + 1u];
      } else if (ctype == 0) {
        r = g = b = src[x];
        if (has_trns_rgb && r == trns_r) a = 0;
      } else if (ctype == 3) {
        uint8_t idx = 0;
        if (depth == 8) {
          idx = src[x];
        } else {
          unsigned shift = 8u - depth - (unsigned)((x * depth) & 7u);
          idx = (uint8_t)((src[(x * depth) >> 3] >> shift) & ((1u << depth) - 1u));
        }
        if ((int)idx < plte_entries) {
          r = plte[idx * 3u]; g = plte[idx * 3u + 1u]; b = plte[idx * 3u + 2u];
        }
        a = trns[idx];
      }
      dst[x * 4u + 0u] = r;
      dst[x * 4u + 1u] = g;
      dst[x * 4u + 2u] = b;
      dst[x * 4u + 3u] = a;
    }
  }
  free(raw);
  *out_rgba = rgba;
  *out_w = (int)w;
  *out_h = (int)h;
  return 1;
}

static inline int pb_png_decode_file_rgba(const char *path, uint8_t **out_rgba,
                                          int *out_w, int *out_h) {
  if (!path || path[0] == '\0')
    return 0;
  FILE *f = fopen(path, "rb");
  if (!f)
    return 0;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return 0;
  }
  long sz = ftell(f);
  if (sz <= 32 || sz > 4 * 1024 * 1024) {
    fclose(f);
    return 0;
  }
  rewind(f);
  uint8_t *buf = (uint8_t *)malloc((size_t)sz);
  if (!buf) {
    fclose(f);
    return 0;
  }
  size_t got = fread(buf, 1, (size_t)sz, f);
  fclose(f);
  int ok = (got == (size_t)sz) ? pb_png_decode_rgba(buf, got, out_rgba, out_w, out_h) : 0;
  free(buf);
  return ok;
}

#endif // PB_ZIP_H
