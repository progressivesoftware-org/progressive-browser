// SPDX-License-Identifier: AGPL-3.0-only
// pb_nojs_html.h: pure-C11 Zero-JS HTML5 tokenizer & block document builder.
// Strips <script>/<style>/<svg> (counting stripped scripts), unwraps
// <noscript>, decodes HTML entities to UTF-8, and extracts clickable links,
// headings, paragraphs, lists, quotes, code blocks, and images.
#ifndef PB_NOJS_HTML_H
#define PB_NOJS_HTML_H

#include "pb_nojs_net.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef enum pb_nojs_block_kind {
  PB_BLK_P = 0,
  PB_BLK_H1,
  PB_BLK_H2,
  PB_BLK_H3,
  PB_BLK_LI,
  PB_BLK_QUOTE,
  PB_BLK_PRE,
  PB_BLK_HR,
  PB_BLK_IMG,
  PB_BLK_FORM_INPUT,
} pb_nojs_block_kind;

typedef struct pb_nojs_span {
  char *text;
  char *href; // NULL if not a link
  int bold;
  int code;
} pb_nojs_span;

typedef struct pb_nojs_block {
  pb_nojs_block_kind kind;
  pb_nojs_span *spans;
  int span_count;
  int span_cap;
  // Optional decoded image for PB_BLK_IMG
  char img_url[1024];
  char img_alt[256];
  uint8_t *img_rgba;
  int img_w;
  int img_h;
  int img_blocked;
  // Optional GET search/text form input for PB_BLK_FORM_INPUT
  char form_action[1024];
  char form_hidden_query[256];
  char input_name[128];
  char input_placeholder[128];
  char input_value[256];
} pb_nojs_block;

static inline int pb_nojs_is_safe_nav_url(const char *url) {
  if (!url || !url[0])
    return 0;
  return (strncasecmp(url, "https://", 8) == 0 ||
          strncasecmp(url, "http://", 7) == 0);
}

static inline void pb_nojs_percent_encode(const char *src, char *dst,
                                          size_t dst_cap) {
  if (!dst || dst_cap == 0)
    return;
  static const char kHex[] = "0123456789ABCDEF";
  size_t ep = 0;
  for (const char *p = src ? src : ""; *p && ep + 4 < dst_cap; ++p) {
    unsigned char c = (unsigned char)*p;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      dst[ep++] = (char)c;
    } else if (c == ' ') {
      dst[ep++] = '+';
    } else {
      dst[ep++] = '%';
      dst[ep++] = kHex[(c >> 4) & 0xFu];
      dst[ep++] = kHex[c & 0xFu];
    }
  }
  dst[ep] = '\0';
}

typedef struct pb_nojs_doc {
  char title[256];
  char base_url[2048];
  pb_nojs_block *blocks;
  int block_count;
  int block_cap;
  int scripts_stripped;
} pb_nojs_doc;

static inline void pb_nojs_doc_free(pb_nojs_doc *doc) {
  if (!doc)
    return;
  for (int i = 0; i < doc->block_count; ++i) {
    pb_nojs_block *b = &doc->blocks[i];
    for (int s = 0; s < b->span_count; ++s) {
      free(b->spans[s].text);
      free(b->spans[s].href);
    }
    free(b->spans);
    free(b->img_rgba);
  }
  free(doc->blocks);
  memset(doc, 0, sizeof(*doc));
}

static inline pb_nojs_block *pb_nojs_doc_add_block(pb_nojs_doc *doc,
                                                   pb_nojs_block_kind kind) {
  if (doc->block_count >= 512)
    return NULL;
  if (doc->block_count == doc->block_cap) {
    int nc = doc->block_cap ? doc->block_cap * 2 : 32;
    pb_nojs_block *nb =
        (pb_nojs_block *)realloc(doc->blocks, (size_t)nc * sizeof(pb_nojs_block));
    if (!nb)
      return NULL;
    doc->blocks = nb;
    doc->block_cap = nc;
  }
  pb_nojs_block *b = &doc->blocks[doc->block_count++];
  memset(b, 0, sizeof(*b));
  b->kind = kind;
  return b;
}

static inline void pb_nojs_block_add_span(pb_nojs_block *b, const char *text,
                                          size_t len, const char *href,
                                          int bold, int code) {
  if (!b || !text || len == 0 || b->span_count >= 256)
    return;
  if (b->span_count == b->span_cap) {
    int nc = b->span_cap ? b->span_cap * 2 : 8;
    pb_nojs_span *ns =
        (pb_nojs_span *)realloc(b->spans, (size_t)nc * sizeof(pb_nojs_span));
    if (!ns)
      return;
    b->spans = ns;
    b->span_cap = nc;
  }
  char *tc = (char *)malloc(len + 1u);
  if (!tc)
    return;
  memcpy(tc, text, len);
  tc[len] = '\0';
  char *hc = NULL;
  if (href && href[0]) {
    size_t hl = strlen(href);
    hc = (char *)malloc(hl + 1u);
    if (hc)
      memcpy(hc, href, hl + 1u);
  }
  pb_nojs_span *sp = &b->spans[b->span_count++];
  sp->text = tc;
  sp->href = hc;
  sp->bold = bold;
  sp->code = code;
}

static inline size_t pb_nojs_encode_utf8(uint32_t cp, char out[4]) {
  if (cp < 0x80u) {
    out[0] = (char)cp;
    return 1u;
  } else if (cp < 0x800u) {
    out[0] = (char)(0xC0u | (cp >> 6));
    out[1] = (char)(0x80u | (cp & 0x3Fu));
    return 2u;
  } else if (cp < 0x10000u) {
    out[0] = (char)(0xE0u | (cp >> 12));
    out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[2] = (char)(0x80u | (cp & 0x3Fu));
    return 3u;
  }
  out[0] = (char)(0xF0u | (cp >> 18));
  out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
  out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
  out[3] = (char)(0x80u | (cp & 0x3Fu));
  return 4u;
}

// Decodes HTML entities from s[0..len) into dst (capacity cap), collapsing
// whitespace when collapse_ws != 0. Returns written byte length.
static inline size_t pb_nojs_decode_text(const char *s, size_t len, char *dst,
                                         size_t cap, int collapse_ws) {
  size_t o = 0;
  int prev_ws = 0;
  for (size_t i = 0; i < len && o + 5u < cap;) {
    char c = s[i];
    if (collapse_ws && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
      if (!prev_ws) {
        dst[o++] = ' ';
        prev_ws = 1;
      }
      ++i;
      continue;
    }
    prev_ws = 0;
    if (c == '&') {
      size_t end = i + 1u;
      while (end < len && end - i < 12u && s[end] != ';' && s[end] != ' ' &&
             s[end] != '<')
        ++end;
      if (end < len && s[end] == ';') {
        size_t elen = end - (i + 1u);
        const char *ent = s + i + 1u;
        uint32_t cp = 0;
        if (elen >= 2u && ent[0] == '#') {
          if (ent[1] == 'x' || ent[1] == 'X')
            cp = (uint32_t)strtoul(ent + 2u, NULL, 16);
          else
            cp = (uint32_t)strtoul(ent + 1u, NULL, 10);
        } else if (elen == 3 && strncasecmp(ent, "amp", 3) == 0) cp = '&';
        else if (elen == 2 && strncasecmp(ent, "lt", 2) == 0) cp = '<';
        else if (elen == 2 && strncasecmp(ent, "gt", 2) == 0) cp = '>';
        else if (elen == 4 && strncasecmp(ent, "quot", 4) == 0) cp = '"';
        else if (elen == 4 && strncasecmp(ent, "apos", 4) == 0) cp = '\'';
        else if (elen == 4 && strncasecmp(ent, "nbsp", 4) == 0) cp = ' ';
        else if (elen == 5 && strncasecmp(ent, "mdash", 5) == 0) cp = 0x2014u;
        else if (elen == 5 && strncasecmp(ent, "ndash", 5) == 0) cp = 0x2013u;
        else if (elen == 5 && strncasecmp(ent, "laquo", 5) == 0) cp = 0x00ABu;
        else if (elen == 5 && strncasecmp(ent, "raquo", 5) == 0) cp = 0x00BBu;
        else if (elen == 4 && strncasecmp(ent, "copy", 4) == 0) cp = 'c';
        else if (elen == 4 && strncasecmp(ent, "bull", 4) == 0) cp = 0x2022u;
        else if (elen == 6 && strncasecmp(ent, "hellip", 6) == 0) cp = 0x2026u;
        if (cp > 0 && cp <= 0x10FFFFu) {
          char u8[4];
          size_t ul = pb_nojs_encode_utf8(cp, u8);
          memcpy(dst + o, u8, ul);
          o += ul;
          i = end + 1u;
          continue;
        }
      }
    }
    dst[o++] = c;
    ++i;
  }
  dst[o] = '\0';
  return o;
}

static inline void pb_nojs_extract_attr(const char *tag_attrs, size_t len,
                                        const char *attr_name, char *out,
                                        size_t cap) {
  out[0] = '\0';
  size_t an = strlen(attr_name);
  size_t i = 0;
  while (i < len) {
    while (i < len && (tag_attrs[i] == ' ' || tag_attrs[i] == '\t' ||
                       tag_attrs[i] == '\r' || tag_attrs[i] == '\n' ||
                       tag_attrs[i] == '/'))
      ++i;
    size_t ks = i;
    while (i < len && tag_attrs[i] != '=' && tag_attrs[i] != ' ' &&
           tag_attrs[i] != '\t' && tag_attrs[i] != '\r' &&
           tag_attrs[i] != '\n' && tag_attrs[i] != '>')
      ++i;
    size_t kl = i - ks;
    while (i < len && (tag_attrs[i] == ' ' || tag_attrs[i] == '\t')) ++i;
    if (i < len && tag_attrs[i] == '=') {
      ++i;
      while (i < len && (tag_attrs[i] == ' ' || tag_attrs[i] == '\t')) ++i;
      size_t vs = i, vl = 0;
      if (i < len && (tag_attrs[i] == '"' || tag_attrs[i] == '\'')) {
        char q = tag_attrs[i++];
        vs = i;
        while (i < len && tag_attrs[i] != q) ++i;
        vl = i - vs;
        if (i < len) ++i;
      } else {
        vs = i;
        while (i < len && tag_attrs[i] != ' ' && tag_attrs[i] != '\t' &&
               tag_attrs[i] != '\r' && tag_attrs[i] != '\n' &&
               tag_attrs[i] != '>')
          ++i;
        vl = i - vs;
      }
      if (kl == an && strncasecmp(tag_attrs + ks, attr_name, an) == 0) {
        pb_nojs_decode_text(tag_attrs + vs, vl, out, cap, 0);
        return;
      }
    }
  }
}

static inline void pb_nojs_parse_plain(const char *text, size_t len,
                                       const char *url, pb_nojs_doc *doc) {
  memset(doc, 0, sizeof(*doc));
  snprintf(doc->base_url, sizeof(doc->base_url), "%s", url ? url : "");
  snprintf(doc->title, sizeof(doc->title), "%s", url ? url : "Plain Text");
  pb_nojs_block *b = pb_nojs_doc_add_block(doc, PB_BLK_PRE);
  if (b && text && len > 0) {
    size_t take = len > 65536u ? 65536u : len;
    pb_nojs_block_add_span(b, text, take, NULL, 0, 1);
  }
}

static inline void pb_nojs_parse_html(const char *html, size_t len,
                                      const char *url, pb_nojs_doc *doc) {
  memset(doc, 0, sizeof(*doc));
  snprintf(doc->base_url, sizeof(doc->base_url), "%s", url ? url : "");

  int in_head = 0, in_title = 0, in_pre = 0, in_bold = 0, in_code = 0;
  int skip_mode = 0; // 1=script, 2=style, 3=svg
  char cur_href[1536] = "";
  char cur_form_action[1024] = "";
  char cur_form_hidden[256] = "";
  int in_form = 0;
  int cur_form_is_get = 0;
  pb_nojs_block *cur_blk = NULL;
  char decoded[8192];

  size_t i = 0;
  while (i < len) {
    if (html[i] == '<') {
      // HTML comment <!-- ... -->
      if (i + 3u < len && html[i + 1] == '!' && html[i + 2] == '-' &&
          html[i + 3] == '-') {
        const char *ce = strstr(html + i + 4u, "-->");
        i = ce ? (size_t)((ce - html) + 3) : len;
        continue;
      }
      size_t te = i + 1u;
      int qch = 0;
      while (te < len) {
        if (qch) {
          if (html[te] == qch) qch = 0;
        } else {
          if (html[te] == '"' || html[te] == '\'') qch = html[te];
          else if (html[te] == '>') break;
        }
        ++te;
      }
      size_t p = i + 1u;
      int closing = 0;
      if (p < te && html[p] == '/') { closing = 1; ++p; }
      size_t ns = p;
      while (p < te && (isalnum((unsigned char)html[p]) || html[p] == '-' ||
                        html[p] == '!'))
        ++p;
      char tname[32] = "";
      size_t nl = p - ns;
      if (nl >= sizeof(tname)) nl = sizeof(tname) - 1;
      for (size_t k = 0; k < nl; ++k)
        tname[k] = (char)tolower((unsigned char)html[ns + k]);
      tname[nl] = '\0';

      const char *attrs = html + p;
      size_t attrs_len = (te > p) ? (te - p) : 0u;
      i = (te < len) ? (te + 1u) : len;

      if (skip_mode) {
        if (closing &&
            ((skip_mode == 1 && strcmp(tname, "script") == 0) ||
             (skip_mode == 2 && strcmp(tname, "style") == 0) ||
             (skip_mode == 3 && strcmp(tname, "svg") == 0))) {
          skip_mode = 0;
        }
        continue;
      }

      if (!closing && strcmp(tname, "script") == 0) {
        doc->scripts_stripped++;
        skip_mode = 1;
        continue;
      }
      if (!closing && strcmp(tname, "style") == 0) { skip_mode = 2; continue; }
      if (!closing && strcmp(tname, "svg") == 0) { skip_mode = 3; continue; }

      if (strcmp(tname, "head") == 0) { in_head = !closing; continue; }
      if (strcmp(tname, "title") == 0) { in_title = !closing; continue; }
      if (strcmp(tname, "body") == 0) { in_head = 0; continue; }
      if (in_head)
        continue;

      if (strcmp(tname, "a") == 0) {
        if (closing) {
          cur_href[0] = '\0';
        } else {
          char raw_href[1536];
          pb_nojs_extract_attr(attrs, attrs_len, "href", raw_href, sizeof(raw_href));
          pb_nojs_resolve_url(doc->base_url, raw_href, cur_href, sizeof(cur_href));
          if (!pb_nojs_is_safe_nav_url(cur_href))
            cur_href[0] = '\0';
        }
      } else if (strcmp(tname, "b") == 0 || strcmp(tname, "strong") == 0) {
        in_bold = !closing;
      } else if (strcmp(tname, "code") == 0 || strcmp(tname, "kbd") == 0 ||
                 strcmp(tname, "tt") == 0) {
        in_code = !closing;
      } else if (strcmp(tname, "pre") == 0) {
        in_pre = !closing;
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_PRE);
      } else if (strcmp(tname, "h1") == 0) {
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_H1);
      } else if (strcmp(tname, "h2") == 0) {
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_H2);
      } else if (strcmp(tname, "h3") == 0 || strcmp(tname, "h4") == 0 ||
                 strcmp(tname, "h5") == 0 || strcmp(tname, "h6") == 0) {
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_H3);
      } else if (strcmp(tname, "li") == 0) {
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_LI);
      } else if (strcmp(tname, "blockquote") == 0) {
        cur_blk = closing ? NULL : pb_nojs_doc_add_block(doc, PB_BLK_QUOTE);
      } else if (strcmp(tname, "p") == 0 || strcmp(tname, "div") == 0 ||
                 strcmp(tname, "article") == 0 || strcmp(tname, "section") == 0 ||
                 strcmp(tname, "tr") == 0 || strcmp(tname, "header") == 0 ||
                 strcmp(tname, "footer") == 0 || strcmp(tname, "main") == 0 ||
                 strcmp(tname, "nav") == 0) {
        cur_blk = NULL;
      } else if (strcmp(tname, "br") == 0) {
        if (cur_blk)
          pb_nojs_block_add_span(cur_blk, "\n", 1, NULL, 0, 0);
      } else if (strcmp(tname, "hr") == 0 && !closing) {
        pb_nojs_doc_add_block(doc, PB_BLK_HR);
        cur_blk = NULL;
      } else if (strcmp(tname, "form") == 0) {
        if (closing) {
          in_form = 0;
          cur_form_is_get = 0;
          cur_form_action[0] = '\0';
          cur_form_hidden[0] = '\0';
        } else {
          in_form = 1;
          cur_form_hidden[0] = '\0';
          char fmethod[32] = "";
          pb_nojs_extract_attr(attrs, attrs_len, "method", fmethod,
                               sizeof(fmethod));
          // Security: never downgrade POST forms into GET URL query strings.
          cur_form_is_get =
              (fmethod[0] == '\0' || strcasecmp(fmethod, "get") == 0) ? 1 : 0;
          char raw_act[1024] = "";
          pb_nojs_extract_attr(attrs, attrs_len, "action", raw_act,
                               sizeof(raw_act));
          if (raw_act[0] != '\0')
            pb_nojs_resolve_url(doc->base_url, raw_act, cur_form_action,
                                sizeof(cur_form_action));
          else
            snprintf(cur_form_action, sizeof(cur_form_action), "%s",
                     doc->base_url);
          if (!pb_nojs_is_safe_nav_url(cur_form_action))
            cur_form_is_get = 0;
        }
        cur_blk = NULL;
      } else if (strcmp(tname, "input") == 0 && !closing && in_form &&
                 cur_form_is_get) {
        char itype[32] = "", iname[128] = "", iph[128] = "", ival[256] = "";
        pb_nojs_extract_attr(attrs, attrs_len, "type", itype, sizeof(itype));
        pb_nojs_extract_attr(attrs, attrs_len, "name", iname, sizeof(iname));
        pb_nojs_extract_attr(attrs, attrs_len, "placeholder", iph, sizeof(iph));
        pb_nojs_extract_attr(attrs, attrs_len, "value", ival, sizeof(ival));
        if (strcasecmp(itype, "hidden") == 0 && iname[0] != '\0') {
          char ek[128], ev[192];
          pb_nojs_percent_encode(iname, ek, sizeof(ek));
          pb_nojs_percent_encode(ival, ev, sizeof(ev));
          size_t hl = strlen(cur_form_hidden);
          size_t kl = strlen(ek);
          size_t vl = strlen(ev);
          size_t need = (hl > 0 ? 1u : 0u) + kl + 1u + vl;
          if (hl + need < sizeof(cur_form_hidden)) {
            if (hl > 0)
              cur_form_hidden[hl++] = '&';
            memcpy(cur_form_hidden + hl, ek, kl);
            hl += kl;
            cur_form_hidden[hl++] = '=';
            memcpy(cur_form_hidden + hl, ev, vl);
            hl += vl;
            cur_form_hidden[hl] = '\0';
          }
          // Back-fill hidden params onto already-seen inputs in the same form.
          for (int k = doc->block_count - 1; k >= 0; --k) {
            if (doc->blocks[k].kind == PB_BLK_FORM_INPUT &&
                strcmp(doc->blocks[k].form_action,
                       cur_form_action[0] ? cur_form_action : doc->base_url) ==
                    0) {
              snprintf(doc->blocks[k].form_hidden_query,
                       sizeof(doc->blocks[k].form_hidden_query), "%s",
                       cur_form_hidden);
            }
          }
        }
        int is_text_input =
            (itype[0] == '\0' || strcasecmp(itype, "text") == 0 ||
             strcasecmp(itype, "search") == 0 || strcasecmp(itype, "url") == 0);
        if (is_text_input && iname[0] != '\0') {
          pb_nojs_block *fb = pb_nojs_doc_add_block(doc, PB_BLK_FORM_INPUT);
          if (fb) {
            snprintf(fb->form_action, sizeof(fb->form_action), "%s",
                     cur_form_action[0] ? cur_form_action : doc->base_url);
            snprintf(fb->form_hidden_query, sizeof(fb->form_hidden_query), "%s",
                     cur_form_hidden);
            snprintf(fb->input_name, sizeof(fb->input_name), "%s", iname);
            snprintf(fb->input_placeholder, sizeof(fb->input_placeholder), "%s",
                     iph[0] ? iph : iname);
            snprintf(fb->input_value, sizeof(fb->input_value), "%s", ival);
          }
          cur_blk = NULL;
        }
      } else if (strcmp(tname, "img") == 0 && !closing) {
        char raw_src[1024], alt[256];
        pb_nojs_extract_attr(attrs, attrs_len, "src", raw_src, sizeof(raw_src));
        pb_nojs_extract_attr(attrs, attrs_len, "alt", alt, sizeof(alt));
        if (raw_src[0] || alt[0]) {
          pb_nojs_block *ib = pb_nojs_doc_add_block(doc, PB_BLK_IMG);
          if (ib) {
            pb_nojs_resolve_url(doc->base_url, raw_src, ib->img_url,
                                sizeof(ib->img_url));
            snprintf(ib->img_alt, sizeof(ib->img_alt), "%s",
                     alt[0] ? alt : "image");
          }
          cur_blk = NULL;
        }
      }
      continue;
    }

    // Text node
    size_t ts = i;
    while (i < len && html[i] != '<')
      ++i;
    if (skip_mode)
      continue;
    size_t tlen = i - ts;
    if (tlen == 0)
      continue;

    if (in_title) {
      size_t dl = pb_nojs_decode_text(html + ts, tlen, decoded, sizeof(decoded), 1);
      size_t cur = strlen(doc->title);
      if (dl > 0 && cur + 1 < sizeof(doc->title)) {
        size_t avail = sizeof(doc->title) - cur - 1;
        size_t take = dl < avail ? dl : avail;
        memcpy(doc->title + cur, decoded, take);
        doc->title[cur + take] = '\0';
      }
      continue;
    }
    if (in_head)
      continue;

    size_t dl = pb_nojs_decode_text(html + ts, tlen, decoded, sizeof(decoded),
                                    in_pre ? 0 : 1);
    // Trim pure-space text when no block is open yet.
    const char *sp = decoded;
    size_t sl = dl;
    if (!in_pre && !cur_blk) {
      while (sl > 0 && *sp == ' ') { ++sp; --sl; }
      if (sl == 0)
        continue;
      cur_blk = pb_nojs_doc_add_block(doc, PB_BLK_P);
    }
    if (cur_blk && sl > 0) {
      pb_nojs_block_add_span(cur_blk, sp, sl, cur_href[0] ? cur_href : NULL,
                             in_bold, in_code || in_pre);
    }
  }

  // Trim title whitespace
  size_t tl = strlen(doc->title);
  while (tl > 0 && (doc->title[tl - 1] == ' ' || doc->title[tl - 1] == '\t'))
    doc->title[--tl] = '\0';
  if (doc->title[0] == '\0')
    snprintf(doc->title, sizeof(doc->title), "%s", url ? url : "Untitled");
}

// Encodes a Zero-JS GET form submission (RFC 3986 percent-encoding) with
// optional pre-encoded hidden query parameters.
static inline int pb_nojs_build_form_get_url_ex(const char *action_url,
                                                const char *hidden_query,
                                                const char *param_name,
                                                const char *query,
                                                char *out_url,
                                                size_t out_cap) {
  if (!action_url || !pb_nojs_is_safe_nav_url(action_url) || !param_name ||
      !param_name[0] || !out_url || out_cap < 16)
    return 0;
  char enc_k[192], enc_v[1024];
  pb_nojs_percent_encode(param_name, enc_k, sizeof(enc_k));
  pb_nojs_percent_encode(query ? query : "", enc_v, sizeof(enc_v));
  const char sep = strchr(action_url, '?') ? '&' : '?';
  int n = 0;
  if (hidden_query && hidden_query[0] != '\0') {
    n = snprintf(out_url, out_cap, "%s%c%s&%s=%s", action_url, sep,
                 hidden_query, enc_k, enc_v);
  } else {
    n = snprintf(out_url, out_cap, "%s%c%s=%s", action_url, sep, enc_k, enc_v);
  }
  return (n > 0 && (size_t)n < out_cap) ? 1 : 0;
}

static inline int pb_nojs_build_form_get_url(const char *action_url,
                                             const char *param_name,
                                             const char *query, char *out_url,
                                             size_t out_cap) {
  return pb_nojs_build_form_get_url_ex(action_url, NULL, param_name, query,
                                       out_url, out_cap);
}

#endif // PB_NOJS_HTML_H
