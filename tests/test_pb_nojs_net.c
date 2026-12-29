// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for pb_net_guard.h 368-host FNV-1a tracker engine, redirect
// unwrapper, and pb_nojs_net.h RFC 6265 FPI cookie jar, SOCKS5h/Tor proxy
// resolution, Referer port preservation, and RFC 8484 DoH wire builder/parser.

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_nojs_net.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  // 1. Unified 368-domain FNV-1a 64-bit tracker host matcher
  CHECK(pb_net_is_tracker_host("doubleclick.net", 1) == 1,
        "Core ad tracker matched at level 1");
  CHECK(pb_net_is_tracker_host("stats.g.doubleclick.net", 1) == 1,
        "Subdomain of tracker matched via suffix walk");
  CHECK(pb_net_is_tracker_host("cdn.segment.com", 1) == 1,
        "Analytics/CDP tracker matched");
  CHECK(pb_net_is_tracker_host("static.hotjar.com", 1) == 1,
        "Session-replay tracker matched");
  CHECK(pb_net_is_tracker_host("fpjs.io", 1) == 1,
        "Fingerprinting tracker matched");
  CHECK(pb_net_is_tracker_host("www.gnu.org", 2) == 0,
        "Legitimate FOSS site not flagged as tracker");
  CHECK(pb_net_is_tracker_host("en.wikipedia.org", 2) == 0,
        "Wikipedia not flagged as tracker");
  CHECK(pb_net_is_tracker_host("doubleclick.net", 0) == 0,
        "Level 0 disables tracker matching");

  // 2. Expanded redirect unwrapper + tracking param stripping
  pb_engine_policy cpol;
  memset(&cpol, 0, sizeof(cpol));
  cpol.strip_tracking_params = 1;
  cpol.block_bounce_tracking = 1;
  char out[2048] = {0};
  int stripped = pb_net_clean_url(
      "https://slack-redir.net/link?url=https%3A%2F%2Fgnu.org%2Fsoftware%2F%3Futm_source%3Dchat%26fbclid%3D123",
      out, sizeof(out), &cpol);
  CHECK(stripped > 0, "slack-redir unwrapped and cleaned");
  CHECK(strcmp(out, "https://gnu.org/software/") == 0,
        "Unwrapped URL has tracking params stripped");

  stripped = pb_net_clean_url(
      "https://t.umblr.com/redirect?z=https%3A%2F%2Fexample.org%2Fpost%3Fgclid%3Dxyz",
      out, sizeof(out), &cpol);
  CHECK(stripped > 0 && strcmp(out, "https://example.org/post") == 0,
        "t.umblr.com ?z= redirect unwrapped and cleaned");

  // 3. Port-preserving strict-origin Referer
  pb_nojs_url u;
  memset(&u, 0, sizeof(u));
  CHECK(pb_nojs_parse_url("https://git.example.org:8443/repo/tree", &u) == 1,
        "URL with custom port parsed");
  char ref[512] = {0};
  pb_nojs_format_origin_referer(&u, ref, sizeof(ref));
  CHECK(strcmp(ref, "https://git.example.org:8443/") == 0,
        "Strict-origin Referer preserves non-default port");

  CHECK(pb_nojs_parse_url("https://git.example.org/repo", &u) == 1,
        "Default port URL parsed");
  pb_nojs_format_origin_referer(&u, ref, sizeof(ref));
  CHECK(strcmp(ref, "https://git.example.org/") == 0,
        "Default port omitted in origin Referer");

  // 4. Proxy resolution: SOCKS5h Tor + per-container proxy + bypass list
  pb_engine_policy pol;
  memset(&pol, 0, sizeof(pol));
  pol.proxy_mode = 3;
  snprintf(pol.proxy_server, sizeof(pol.proxy_server),
           "socks5h://127.0.0.1:9050");
  snprintf(pol.proxy_bypass_list, sizeof(pol.proxy_bypass_list),
           "localhost, 127.0.0.1, .internal");
  pb_nojs_proxy_endpoint ep;
  pb_nojs_resolve_proxy(&pol, "default",
                        "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion",
                        &ep);
  CHECK(ep.kind == 2 && strcmp(ep.host, "127.0.0.1") == 0 && ep.port == 9050,
        "SOCKS5h proxy resolved for .onion");
  pb_nojs_resolve_proxy(&pol, "default", "printer.internal", &ep);
  CHECK(ep.kind == 0, "Bypass list skips proxy for .internal host");

  // 5. RFC 6265 First-Party-Isolated Cookie Jar
  pb_nojs_clear_cookies_jar("all");
  pb_nojs_store_set_cookie_ex(0, "example.org", "example.org",
                              "session=alpha; Path=/app; Secure; Max-Age=3600",
                              30);
  pb_nojs_store_set_cookie_ex(0, "other-site.org", "example.org",
                              "session=beta; Path=/app; Secure; Max-Age=3600",
                              30);
  char chdr[512] = {0};
  pb_nojs_build_cookie_header_ex(0, "example.org", "example.org", "/app/page",
                                 1, chdr, sizeof(chdr));
  CHECK(strcmp(chdr, "session=alpha") == 0,
        "FPI returns first-party cookie for example.org");
  pb_nojs_build_cookie_header_ex(0, "other-site.org", "example.org",
                                 "/app/page", 1, chdr, sizeof(chdr));
  CHECK(strcmp(chdr, "session=beta") == 0,
        "FPI isolates cookie jar by top-level site");
  pb_nojs_build_cookie_header_ex(0, "example.org", "example.org", "/app/page",
                                 0, chdr, sizeof(chdr));
  CHECK(chdr[0] == '\0', "Secure cookie withheld over plaintext HTTP");
  pb_nojs_build_cookie_header_ex(0, "example.org", "example.org", "/other", 1,
                                 chdr, sizeof(chdr));
  CHECK(chdr[0] == '\0', "Path=/app cookie withheld on /other");
  // Max-Age=0 deletes cookie
  pb_nojs_store_set_cookie_ex(0, "example.org", "example.org",
                              "session=alpha; Path=/app; Max-Age=0", 30);
  pb_nojs_build_cookie_header_ex(0, "example.org", "example.org", "/app/page",
                                 1, chdr, sizeof(chdr));
  CHECK(chdr[0] == '\0', "Max-Age=0 deletes cookie cleanly");

  // 6. RFC 8484 DoH DNS wire query builder & A-record parser
  uint8_t qbuf[128] = {0};
  size_t qlen = pb_nojs_build_dns_query("www.gnu.org", 1, qbuf, sizeof(qbuf));
  CHECK(qlen > 12, "DNS wire query built cleanly");
  // Synthesize minimal DNS response with 1 A record (209.51.188.116)
  uint8_t rbuf[256] = {0};
  memcpy(rbuf, qbuf, qlen);
  rbuf[2] = 0x81;
  rbuf[3] = 0x80;
  rbuf[7] = 1; // ANCOUNT=1
  size_t pos = qlen;
  rbuf[pos++] = 0xC0;
  rbuf[pos++] = 0x0C; // pointer to QNAME
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x01; // TYPE A
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x01; // CLASS IN
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x3C; // TTL 60
  rbuf[pos++] = 0x00;
  rbuf[pos++] = 0x04; // RDLENGTH 4
  rbuf[pos++] = 209;
  rbuf[pos++] = 51;
  rbuf[pos++] = 188;
  rbuf[pos++] = 116;
  char ip[64] = {0};
  CHECK(pb_nojs_parse_dns_a(rbuf, pos, ip, sizeof(ip)) == 1 &&
            strcmp(ip, "209.51.188.116") == 0,
        "DNS wire A-record parsed cleanly");

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_nojs_net tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_nojs_net tests PASSED!\n");
  return 0;
}
