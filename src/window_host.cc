// SPDX-License-Identifier: AGPL-3.0-only
// window_host.cc: runs the progressive-browser program inside skiff's SDL3/Skia
// native window.
import std;
import skiff.platform.window;
import skiff.platform.events;
import pb.app.program;

int pb_run(pb::app::program &one, const skiff::platform::window::options &how,
           const skiff::platform::events::kinds &kinds) {
  return skiff::platform::window::run(one, how, kinds);
}
