// SPDX-License-Identifier: AGPL-3.0-only
// Desktop entrypoint: executes Chromium/CEF helper subprocesses before SDL3 or
// Skia initialize, then launches the browser window on the main process.
#include "engine/pb_engine_capi.h"
#include "engine/pb_net_guard.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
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

void isolate_private_tmpdir(int argc, char **argv) noexcept {
#if defined(__linux__)
  // Critique #70: redirect TMPDIR away from shared /tmp into a 0700 private
  // directory so Chromium never leaves .org.chromium.* forensic traces in /tmp.
  std::string base;
  for (int i = 1; i < argc; ++i) {
    if (argv[i] && std::strncmp(argv[i], "--profile=", 10) == 0 &&
        argv[i][10] != '\0') {
      base = std::string(argv[i] + 10) + "/tmp";
      break;
    }
  }
  if (base.empty()) {
    if (const char *xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && xdg[0] != '\0') {
      base = std::string(xdg) + "/pb-tmp";
    } else if (const char *home = std::getenv("HOME"); home && home[0] != '\0') {
      base = std::string(home) + "/.cache/progressive-browser-tmp";
    }
  }
  if (!base.empty()) {
    (void)mkdir(base.c_str(), 0700);
    (void)chmod(base.c_str(), 0700);
    (void)setenv("TMPDIR", base.c_str(), 1);
  }
#else
  (void)argc;
  (void)argv;
#endif
}
} // namespace

int main(int argc, char **argv) {
  harden_process_memory();
  isolate_private_tmpdir(argc, argv);

  // Critique #70: Strip --remote-debugging-port / --remote-debugging-pipe
  // unless PB_ALLOW_REMOTE_DEBUG=1 is explicitly set by the operator.
  const char *allow_dbg = std::getenv("PB_ALLOW_REMOTE_DEBUG");
  const bool permit_dbg = (allow_dbg && allow_dbg[0] == '1');
  std::vector<char *> filtered;
  filtered.reserve(static_cast<std::size_t>(argc) + 1);
  if (argc > 0)
    filtered.push_back(argv[0]);
  for (int i = 1; i < argc; ++i) {
    if (!permit_dbg && pb_net_is_remote_debug_arg(argv[i]))
      continue;
    filtered.push_back(argv[i]);
  }
  filtered.push_back(nullptr);
  int f_argc = static_cast<int>(filtered.size()) - 1;
  char **f_argv = filtered.data();

  const int subprocess_code = pb_engine_preinit(f_argc, f_argv);
  if (subprocess_code >= 0)
    return subprocess_code;
  return pb_main(f_argc, f_argv);
}
