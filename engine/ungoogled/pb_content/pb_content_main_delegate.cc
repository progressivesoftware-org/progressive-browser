// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_main_delegate.cc: configures Chromium //content/ startup switches
// for Progressive Browser's ungoogled / FSDG / hardened-no-jit profiles across
// Desktop Linux and Android.
#include "pb_content_embedder.h"

#include <cstdlib>

#include "base/command_line.h"
#include "content/public/common/content_switches.h"

namespace pb_content {

PbContentMainDelegate::PbContentMainDelegate() = default;
PbContentMainDelegate::~PbContentMainDelegate() = default;

std::optional<int> PbContentMainDelegate::BasicStartupComplete() {
  auto *cmd = base::CommandLine::ForCurrentProcess();

  // Baseline ungoogled privacy & zero-background-traffic hardening.
  cmd->AppendSwitch("disable-background-networking");
  cmd->AppendSwitch("disable-sync");
  cmd->AppendSwitch("disable-component-update");
  cmd->AppendSwitch("disable-domain-reliability");
  cmd->AppendSwitch("disable-breakpad");
  cmd->AppendSwitch("disable-client-side-phishing-detection");
  cmd->AppendSwitch("metrics-recording-only");
  cmd->AppendSwitch("no-first-run");
  cmd->AppendSwitch("no-default-browser-check");

  const pb_engine_policy pol = SnapshotPolicy();
  if (pol.webrtc_disable_non_proxied_udp) {
    cmd->AppendSwitchASCII("force-webrtc-ip-handling-policy",
                           "disable_non_proxied_udp");
  }

#if PB_CONTENT_JITLESS
  // Hardened zero-JIT profile: Ignition interpreter only, no RWX JIT pages.
  cmd->AppendSwitchASCII("js-flags", "--jitless --no-expose-wasm");
#endif

#if defined(__ANDROID__)
  // Allow early single-process bringup before ChildProcessService wiring when
  // PB_ANDROID_SINGLE_PROCESS=1 is set in the environment.
  const char *sp = std::getenv("PB_ANDROID_SINGLE_PROCESS");
  if (sp && sp[0] == '1') {
    cmd->AppendSwitch(switches::kSingleProcess);
  }
#else
  // Desktop Linux direct //content/ runs headless/OSR into skiff's SDL3 window.
  if (!cmd->HasSwitch("ozone-platform")) {
    cmd->AppendSwitchASCII("ozone-platform", "headless");
  }
#endif

  return std::nullopt;
}

void PbContentMainDelegate::PreSandboxStartup() {}

content::ContentBrowserClient *
PbContentMainDelegate::CreateContentBrowserClient() {
  if (!browser_client_) {
    browser_client_ = std::make_unique<PbContentBrowserClient>();
  }
  return browser_client_.get();
}

} // namespace pb_content
