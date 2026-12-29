// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for pb_filter_list.h (native ABP/uBlock Origin/hosts filter engine).

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_filter_list.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  pb_fl_engine eng;
  pb_fl_init(&eng);

  const char *list =
      "! Title: Progressive Browser Test Filter List\n"
      "# Hosts file section\n"
      "0.0.0.0 telemetry.example.net\n"
      "127.0.0.1 pixel.adcorp.org # inline comment\n"
      "0.0.0.0 localhost\n"
      "||banner.ads.test^\n"
      "@@||safe.banner.ads.test^\n"
      "||analytics.cdn.test^$third-party,script\n"
      "||cdn.media.test/tracker.js$domain=news.example|~trusted.news.example\n"
      "/beacon.gif$image\n"
      "@@/beacon.gif$image,domain=allowed.example\n"
      "example.org##.ad-banner\n";

  size_t loaded = pb_fl_load_text(&eng, list);
  CHECK(loaded >= 8, "Parsed hosts + ABP rules (ignoring comments/cosmetics/localhost)");

  // 1. Hosts file entries + subdomain walk
  CHECK(pb_fl_should_block(&eng, "https://telemetry.example.net/v1", "https://site.org/",
                           PB_FL_RT_XHR) == 1,
        "Hosts 0.0.0.0 rule blocks exact domain");
  CHECK(pb_fl_should_block(&eng, "https://sub.pixel.adcorp.org/p.png", "https://site.org/",
                           PB_FL_RT_IMAGE) == 1,
        "Hosts 127.0.0.1 rule blocks subdomain");
  CHECK(pb_fl_should_block(&eng, "http://localhost:8080/", "http://localhost:8080/",
                           PB_FL_RT_MAIN_FRAME) == 0,
        "localhost entry ignored safely");

  // 2. ABP domain anchor + @@ exception precedence
  CHECK(pb_fl_should_block(&eng, "https://img.banner.ads.test/a.jpg", "https://site.org/",
                           PB_FL_RT_IMAGE) == 1,
        "||banner.ads.test^ blocks subdomain");
  CHECK(pb_fl_should_block(&eng, "https://safe.banner.ads.test/a.jpg", "https://site.org/",
                           PB_FL_RT_IMAGE) == 0,
        "@@||safe.banner.ads.test^ exception overrides block");

  // 3. $third-party + $script modifiers
  CHECK(pb_fl_should_block(&eng, "https://analytics.cdn.test/s.js", "https://blog.org/post",
                           PB_FL_RT_SCRIPT) == 1,
        "$third-party,script blocks cross-site script");
  CHECK(pb_fl_should_block(&eng, "https://analytics.cdn.test/s.js", "https://cdn.test/home",
                           PB_FL_RT_SCRIPT) == 0,
        "$third-party skips first-party request");
  CHECK(pb_fl_should_block(&eng, "https://analytics.cdn.test/logo.png", "https://blog.org/post",
                           PB_FL_RT_IMAGE) == 0,
        "$script skips image resource");

  // 4. $domain=news.example|~trusted.news.example
  CHECK(pb_fl_should_block(&eng, "https://cdn.media.test/tracker.js",
                           "https://www.news.example/article", PB_FL_RT_SCRIPT) == 1,
        "$domain=news.example blocks on matching initiator");
  CHECK(pb_fl_should_block(&eng, "https://cdn.media.test/tracker.js",
                           "https://trusted.news.example/article", PB_FL_RT_SCRIPT) == 0,
        "$domain=~trusted.news.example excludes negated subdomain");
  CHECK(pb_fl_should_block(&eng, "https://cdn.media.test/tracker.js",
                           "https://other.org/", PB_FL_RT_SCRIPT) == 0,
        "$domain skips unrelated initiator");

  // 5. Substring path rule + rich @@ exception
  CHECK(pb_fl_should_block(&eng, "https://any.site/beacon.gif", "https://pub.example/",
                           PB_FL_RT_IMAGE) == 1,
        "/beacon.gif$image blocks matching image");
  CHECK(pb_fl_should_block(&eng, "https://any.site/beacon.gif", "https://allowed.example/",
                           PB_FL_RT_IMAGE) == 0,
        "@@/beacon.gif$image,domain=allowed.example allows exception");
  CHECK(pb_fl_should_block(&eng, "https://www.gnu.org/index.html", "https://www.gnu.org/",
                           PB_FL_RT_MAIN_FRAME) == 0,
        "Clean FOSS page untouched");

  pb_fl_free(&eng);

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_filter_list tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_filter_list tests PASSED!\n");
  return 0;
}
