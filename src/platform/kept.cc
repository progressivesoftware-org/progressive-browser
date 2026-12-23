// SPDX-License-Identifier: AGPL-3.0-only
// pb.platform.kept: cache directory for Skia's compiled GPU shader programs.
module;
#include <SDL3/SDL.h>

export module pb.platform.kept;

import std;

export namespace pb::platform {

[[nodiscard]] std::string programs_dir() {
#if defined(__EMSCRIPTEN__)
  return {};
#else
  char *path = SDL_GetPrefPath("progressive-browser", "gpu-programs");
  if (!path)
    return {};
  std::string out{path};
  SDL_free(path);
  return out;
#endif
}

} // namespace pb::platform
