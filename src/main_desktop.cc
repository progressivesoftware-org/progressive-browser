// SPDX-License-Identifier: AGPL-3.0-only
// Desktop entrypoint: executes Chromium/CEF helper subprocesses before SDL3 or
// Skia initialize, then launches the browser window on the main process.
#include "engine/pb_engine_capi.h"

int pb_main(int argc, char **argv);

int main(int argc, char **argv) {
  const int subprocess_code = pb_engine_preinit(argc, argv);
  if (subprocess_code >= 0)
    return subprocess_code;
  return pb_main(argc, argv);
}
