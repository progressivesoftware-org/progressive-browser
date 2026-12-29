// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for PB-GeckoExt (pb_ext_manifest.h DNR + match patterns).

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_ext_manifest.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  // 1. Match patterns including ws:// and wss://
  CHECK(pb_ext_match_pattern("<all_urls>", "https://example.org/a") == 1,
        "<all_urls> matches https");
  CHECK(pb_ext_match_pattern("<all_urls>", "wss://socket.example.org/ws") == 1,
        "<all_urls> matches wss");
  CHECK(pb_ext_match_pattern("wss://*.example.org/*", "wss://chat.example.org/v1") == 1,
        "wss:// subdomain pattern matches");
  CHECK(pb_ext_match_pattern("wss://*.example.org/*", "https://chat.example.org/v1") == 0,
        "wss:// pattern does not match https");
  CHECK(pb_ext_match_pattern("*://example.org/docs/*", "ws://example.org/docs/live") == 1,
        "*:// pattern matches ws");

  // 2. Upgraded DNR evaluation: multi-domain, excluded domains, initiator,
  //    domainType (thirdParty/firstParty), resourceTypes, upgradeScheme, and
  //    equal-priority action precedence (allow > block > upgradeScheme > redirect).
  pb_ext_dnr_rule rules[6];
  memset(rules, 0, sizeof(rules));

  // Rule 0: block tracker.test & ads.test on third-party script/xmlhttprequest
  rules[0].id = 1;
  rules[0].priority = 1;
  rules[0].action = PB_DNR_BLOCK;
  snprintf(rules[0].request_domain, sizeof(rules[0].request_domain),
           "tracker.test|ads.test");
  snprintf(rules[0].excluded_domains, sizeof(rules[0].excluded_domains),
           "safe.ads.test");
  rules[0].domain_type = 2; // thirdParty only
  rules[0].resource_types_mask =
      pb_ext_dnr_rt_bit("script") | pb_ext_dnr_rt_bit("xmlhttprequest");

  // Rule 1: allow exception on equal priority for allowed.tracker.test
  rules[1].id = 2;
  rules[1].priority = 1;
  rules[1].action = PB_DNR_ALLOW;
  snprintf(rules[1].request_domain, sizeof(rules[1].request_domain),
           "allowed.tracker.test");

  // Rule 2: upgradeScheme for insecure.example
  rules[2].id = 3;
  rules[2].priority = 1;
  rules[2].action = PB_DNR_UPGRADE_SCHEME;
  snprintf(rules[2].request_domain, sizeof(rules[2].request_domain),
           "insecure.example");

  // Rule 3: initiator-scoped redirect (only when initiated from news.example)
  rules[3].id = 4;
  rules[3].priority = 2;
  rules[3].action = PB_DNR_REDIRECT;
  snprintf(rules[3].url_filter, sizeof(rules[3].url_filter), "/embed.js");
  snprintf(rules[3].initiator_domains, sizeof(rules[3].initiator_domains),
           "news.example");
  snprintf(rules[3].redirect_url, sizeof(rules[3].redirect_url),
           "https://local.invalid/noop.js");

  char redir[512] = {0};

  // Multi-domain hit (2nd domain in pipe list) on 3rd-party script
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://cdn.ads.test/a.js",
                                 "https://publisher.org/page",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == PB_DNR_BLOCK,
        "Multi-domain 3rd-party script blocked");

  // Excluded subdomain NOT blocked
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://safe.ads.test/a.js",
                                 "https://publisher.org/page",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == 0,
        "excludedRequestDomains honored");

  // First-party request NOT blocked by thirdParty-only rule
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://ads.test/a.js",
                                 "https://ads.test/home",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == 0,
        "domainType=thirdParty skips first-party request");

  // Resource type mismatch (image not in script|xmlhttprequest)
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://ads.test/logo.png",
                                 "https://publisher.org/page",
                                 pb_ext_dnr_rt_bit("image"), redir,
                                 sizeof(redir)) == 0,
        "resourceTypes mask skips non-matching resource");

  // Equal-priority allow overrides block
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://allowed.tracker.test/s.js",
                                 "https://publisher.org/page",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == PB_DNR_ALLOW,
        "Equal-priority allow overrides block");

  // upgradeScheme upgrades http:// -> https://
  redir[0] = '\0';
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "http://insecure.example/article",
                                 "https://publisher.org/",
                                 pb_ext_dnr_rt_bit("main_frame"), redir,
                                 sizeof(redir)) == PB_DNR_REDIRECT,
        "upgradeScheme returns redirect action");
  CHECK(strcmp(redir, "https://insecure.example/article") == 0,
        "upgradeScheme rewrites http:// to https://");

  // initiatorDomains matches news.example, skips blog.example
  redir[0] = '\0';
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://cdn.example/embed.js",
                                 "https://www.news.example/story",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == PB_DNR_REDIRECT &&
            strcmp(redir, "https://local.invalid/noop.js") == 0,
        "initiatorDomains matches subdomain and redirects");
  CHECK(pb_ext_eval_dnr_rules_ex(rules, 4, "https://cdn.example/embed.js",
                                 "https://blog.example/post",
                                 pb_ext_dnr_rt_bit("script"), redir,
                                 sizeof(redir)) == 0,
        "initiatorDomains skips non-matching initiator");

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_ext_engine tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_ext_engine tests PASSED!\n");
  return 0;
}
