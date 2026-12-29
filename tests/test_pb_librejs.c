// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for pb_librejs.h (native GNU LibreJS Free JavaScript license gate).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_librejs.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  char lic[96] = {0};

  // 1. GNU LibreJS magnet URI header (GPL-3.0-or-later & AGPL-3.0)
  const char *gpl3_js =
      "// @license magnet:?xt=urn:btih:1f739d935676111cfff4b4693e3816e664797050&dn=gpl-3.0.txt GPL-v3\n"
      "function greet(x) { return fetch('/api/' + x); }\n"
      "// @license-end\n";
  CHECK(pb_librejs_check_source(gpl3_js, strlen(gpl3_js), lic, sizeof(lic)) ==
            PB_LIBREJS_FREE_MAGNET,
        "GPL-3.0 magnet URI recognized as free");
  CHECK(strcmp(lic, "GPL-3.0-or-later") == 0, "GPL-3.0 license name extracted");

  const char *agpl_js =
      "/* @license magnet:?xt=urn:btih:0b31508aeb0634b347b8270c7bee4d411b5d4109&dn=agpl-3.0.txt AGPL */\n"
      "window.addEventListener('load', () => console.log('free'));\n"
      "/* @license-end */\n";
  CHECK(pb_librejs_check_source(agpl_js, strlen(agpl_js), lic, sizeof(lic)) ==
            PB_LIBREJS_FREE_MAGNET,
        "AGPL-3.0 magnet URI recognized as free");

  // 2. SPDX-License-Identifier simple & compound expressions
  const char *spdx_mit =
      "// SPDX-License-Identifier: MIT\n"
      "const app = () => fetch('/data');\n";
  CHECK(pb_librejs_check_source(spdx_mit, strlen(spdx_mit), lic, sizeof(lic)) ==
            PB_LIBREJS_FREE_SPDX,
        "SPDX MIT recognized as free");

  const char *spdx_dual_or =
      "/* SPDX-License-Identifier: Proprietary-1.0 OR Apache-2.0 */\n"
      "fetch('/ok');\n";
  CHECK(pb_librejs_check_source(spdx_dual_or, strlen(spdx_dual_or), lic,
                                sizeof(lic)) == PB_LIBREJS_FREE_SPDX,
        "SPDX OR with one free license allowed");

  const char *spdx_mixed_and =
      "/* SPDX-License-Identifier: MIT AND Proprietary-EULA */\n"
      "fetch('/nope');\n";
  CHECK(pb_librejs_check_source(spdx_mixed_and, strlen(spdx_mixed_and), lic,
                                sizeof(lic)) == PB_LIBREJS_NONFREE,
        "SPDX AND with proprietary clause rejected");

  // 3. @licstart / @licend notice
  const char *licstart_js =
      "// @licstart The following is the entire license notice for this code.\n"
      "// Released under the GNU General Public License v3.\n"
      "// @licend The above is the entire license notice.\n"
      "fetch('/gnu');\n";
  CHECK(pb_librejs_check_source(licstart_js, strlen(licstart_js), lic,
                                sizeof(lic)) == PB_LIBREJS_FREE_LICSTART,
        "@licstart/@licend with free license notice recognized");

  // 4. Trivial script heuristic vs nontrivial proprietary script
  const char *trivial_js = "document.title = 'Progressive Browser';";
  CHECK(pb_librejs_check_source(trivial_js, strlen(trivial_js), lic,
                                sizeof(lic)) == PB_LIBREJS_TRIVIAL,
        "Short harmless inline script allowed as trivial");

  const char *nontrivial_eval = "eval(atob('YWxlcnQoMSk='));";
  CHECK(pb_librejs_check_source(nontrivial_eval, strlen(nontrivial_eval), lic,
                                sizeof(lic)) == PB_LIBREJS_NONFREE,
        "Unlicensed eval() script rejected as non-free");

  const char *nontrivial_fetch = "fetch('https://tracker.example/beacon');";
  CHECK(pb_librejs_check_source(nontrivial_fetch, strlen(nontrivial_fetch), lic,
                                sizeof(lic)) == PB_LIBREJS_NONFREE,
        "Unlicensed fetch() script rejected as non-free");

  // 5. Network-level URL decision across modes 0/1/2
  pb_engine_policy pol;
  memset(&pol, 0, sizeof(pol));
  pol.librejs_mode = 0;
  CHECK(pb_librejs_should_block_script_url("https://site.example/app.js", &pol) == 0,
        "Mode 0 (Off) never blocks");
  pol.librejs_mode = 1;
  CHECK(pb_librejs_should_block_script_url("https://site.example/app.js", &pol) == 0,
        "Mode 1 (Audit) audits without blocking");
  pol.librejs_mode = 2;
  CHECK(pb_librejs_should_block_script_url("https://site.example/app.js", &pol) == 1,
        "Mode 2 (Enforce) blocks unverified proprietary script URL");
  CHECK(pb_librejs_should_block_script_url("https://www.gnu.org/script.js", &pol) == 0,
        "Mode 2 (Enforce) allows known-free GNU script host");
  CHECK(pb_librejs_should_block_script_url("chrome-extension://abc/bg.js", &pol) == 0,
        "Mode 2 (Enforce) allows internal extension scripts");

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_librejs tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_librejs tests PASSED!\n");
  return 0;
}
