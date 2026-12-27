// SPDX-License-Identifier: AGPL-3.0-only
// Desktop entrypoint: executes Chromium/CEF helper subprocesses before SDL3 or
// Skia initialize, then launches the browser window on the main process.
#include "engine/pb_engine_capi.h"

#include <cstdlib>
#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/resource.h>
#endif

int pb_main(int argc, char **argv);

namespace {
void harden_process_memory() noexcept {
#if defined(__linux__)
  // Critiques #52 & #54: block ptrace attachment from same-UID processes and
  // prevent core dumps containing decrypted vault keys or session secrets.
  if (const char *allow = std::getenv("PB_ALLOW_CORE_DUMPS");
      allow && allow[0] == '1') {
    return;
  }
  struct rlimit rl{};
  rl.rlim_cur = 0;
  rl.rlim_max = 0;
  (void)setrlimit(RLIMIT_CORE, &rl);
  (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
}
} // namespace

int main(int argc, char **argv) {
  harden_process_memory();
  const int subprocess_code = pb_engine_preinit(argc, argv);
  if (subprocess_code >= 0)
    return subprocess_code;
  return pb_main(argc, argv);
}
