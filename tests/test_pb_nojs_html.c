// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for pb_nojs_html.h (Zero-JS HTML5 parser, <script> stripping,
// <noscript> unwrapping, entity decoding, and interactive GET <form> builder).

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_nojs_html.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  const char *html =
      "<!doctype html><html><head><title>GNU &amp; FOSS Search</title>"
      "<script>alert('tracking');</script></head><body>"
      "<h1>Free Software</h1>"
      "<noscript><p>Zero-JS works cleanly!</p></noscript>"
      "<script>fetch('/evil');</script>"
      "<form action=\"/html/\" method=\"get\">"
      "<input type=\"search\" name=\"q\" placeholder=\"Search the web\">"
      "<input type=\"submit\" value=\"Go\">"
      "</form>"
      "<p><a href=\"/about\">About &mdash; Details</a></p>"
      "</body></html>";

  pb_nojs_doc doc;
  pb_nojs_parse_html(html, strlen(html), "https://html.duckduckgo.com/", &doc);

  CHECK(strcmp(doc.title, "GNU & FOSS Search") == 0,
        "Title decoded HTML entities properly");
  CHECK(doc.scripts_stripped == 2,
        "Both <script> blocks stripped and counted");

  int found_noscript = 0;
  int found_form = 0;
  int found_link = 0;
  for (int i = 0; i < doc.block_count; ++i) {
    const pb_nojs_block *b = &doc.blocks[i];
    if (b->kind == PB_BLK_FORM_INPUT) {
      found_form = 1;
      CHECK(strcmp(b->form_action, "https://html.duckduckgo.com/html/") == 0,
            "Relative form action resolved cleanly");
      CHECK(strcmp(b->input_name, "q") == 0, "Form input name extracted");
      CHECK(strcmp(b->input_placeholder, "Search the web") == 0,
            "Form input placeholder extracted");
    }
    for (int s = 0; s < b->span_count; ++s) {
      if (b->spans[s].text && strstr(b->spans[s].text, "Zero-JS works cleanly!"))
        found_noscript = 1;
      if (b->spans[s].href &&
          strcmp(b->spans[s].href, "https://html.duckduckgo.com/about") == 0)
        found_link = 1;
    }
  }
  CHECK(found_noscript == 1, "<noscript> content preserved in Zero-JS mode");
  CHECK(found_form == 1, "<form><input type=search> extracted as interactive block");
  CHECK(found_link == 1, "Relative <a> href resolved cleanly");

  // Test GET form submission URL encoding
  char out[512] = {0};
  CHECK(pb_nojs_build_form_get_url("https://html.duckduckgo.com/html/", "q",
                                   "free software & privacy", out, sizeof(out)) == 1,
        "GET form URL built");
  CHECK(strcmp(out, "https://html.duckduckgo.com/html/?q=free+software+%26+privacy") == 0,
        "GET form query percent-encoded per RFC 3986");

  CHECK(pb_nojs_build_form_get_url("https://en.wikipedia.org/w/index.php?title=Special:Search",
                                   "search", "GNU Guix", out, sizeof(out)) == 1 &&
            strcmp(out, "https://en.wikipedia.org/w/index.php?title=Special:Search&search=GNU+Guix") == 0,
        "Existing query string appended with '&'");

  pb_nojs_doc_free(&doc);

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_nojs_html tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_nojs_html tests PASSED!\n");
  return 0;
}
