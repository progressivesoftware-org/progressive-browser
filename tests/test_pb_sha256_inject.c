// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for pb_sha256.h (FIPS 180-4 SHA-256 + TLS TOFU pin detector) and
// pb_page_inject.h (seeded anti-fingerprinting JS + Reader Mode generator).

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb_page_inject.h"
#include "pb_sha256.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

int main(void) {
  // 1. FIPS 180-4 SHA-256 NIST vectors: "" and "abc"
  char hex[128] = {0};
  pb_sha256_colon_hex((const uint8_t *)"", 0, hex, sizeof(hex));
  CHECK(strcmp(hex,
               "E3:B0:C4:42:98:FC:1C:14:9A:FB:F4:C8:99:6F:B9:24:"
               "27:AE:41:E4:64:9B:93:4C:A4:95:99:1B:78:52:B8:55") == 0,
        "SHA-256 empty string matches NIST vector");

  pb_sha256_colon_hex((const uint8_t *)"abc", 3, hex, sizeof(hex));
  CHECK(strcmp(hex,
               "BA:78:16:BF:8F:01:CF:EA:41:41:40:DE:5D:AE:22:23:"
               "B0:03:61:A3:96:17:7A:9C:B4:10:FF:61:F2:00:15:AD") == 0,
        "SHA-256 'abc' matches NIST vector");

  // 2. TLS TOFU Certificate Pin Anomaly Detector
  pb_tls_tofu_clear();
  CHECK(pb_tls_tofu_check("gnu.org", "AA:BB:CC") == 0,
        "First-seen certificate pins cleanly");
  CHECK(pb_tls_tofu_check("gnu.org", "AA:BB:CC") == 0,
        "Matching certificate passes TOFU check");
  CHECK(pb_tls_tofu_check("gnu.org", "DD:EE:FF") == 1,
        "Unexpected leaf cert change flagged by TOFU");
  pb_tls_tofu_clear();
  CHECK(pb_tls_tofu_check("gnu.org", "DD:EE:FF") == 0,
        "New Identity TOFU clear resets pin table");

  // 3. Seeded anti-fingerprinting runtime script generator
  pb_engine_policy pol;
  memset(&pol, 0, sizeof(pol));
  pol.fp_resist_fingerprinting = 1;
  pol.fp_canvas_noise = 1;
  pol.fp_webgl_mask = 1;
  pol.fp_audio_noise = 1;
  pol.fp_cap_hardware = 1;
  pol.fp_spoof_timezone_utc = 1;
  pol.send_gpc = 1;
  pol.send_dnt = 1;
  pol.disable_eme = 1;
  pol.fingerprint_seed = 0x1122334455667788ULL;

  char js1[8192] = {0};
  char js2[8192] = {0};
  size_t n1 = pb_build_privacy_inject_js(&pol, js1, sizeof(js1));
  CHECK(n1 > 500, "Anti-FP script generated cleanly");
  CHECK(strstr(js1, "globalPrivacyControl") != NULL, "GPC JS defense present");
  CHECK(strstr(js1, "requestMediaKeySystemAccess") != NULL, "EME kill present");
  CHECK(strstr(js1, "getBoundingClientRect") != NULL, "ClientRects noise present");

  pol.fingerprint_seed = 0x8877665544332211ULL;
  size_t n2 = pb_build_privacy_inject_js(&pol, js2, sizeof(js2));
  CHECK(n2 > 500 && strcmp(js1, js2) != 0,
        "Rotating fingerprint_seed changes generated anti-FP PRNG seed");

  // 4. Clean-room Reader Mode JS generator (Dark & Light)
  char rdark[4096] = {0}, rlight[4096] = {0};
  CHECK(pb_build_reader_mode_js(1, rdark, sizeof(rdark)) > 300,
        "Dark Reader Mode JS generated");
  CHECK(pb_build_reader_mode_js(0, rlight, sizeof(rlight)) > 300,
        "Light Reader Mode JS generated");
  CHECK(strstr(rdark, "#18181f") != NULL && strstr(rlight, "#faf9f5") != NULL,
        "Reader Mode respects dark vs light theme palettes");

  if (g_failures > 0) {
    fprintf(stderr, "FAILED: %d pb_sha256_inject tests failed.\n", g_failures);
    return 1;
  }
  printf("ALL pb_sha256_inject tests PASSED!\n");
  return 0;
}
