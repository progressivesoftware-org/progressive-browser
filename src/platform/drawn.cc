// SPDX-License-Identifier: AGPL-3.0-only
// pb.platform.drawn: probes whether an OpenGL context is available before
// opening the SDL3 window so headless environments fall back cleanly to Skia
// software rasterization.
module;
#include <SDL3/SDL.h>

export module pb.platform.drawn;

import std;

export namespace pb::platform {

[[nodiscard]] bool gpu_can_be_had() {
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
  return true;
#else
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    return false;
  SDL_Window *probe =
      SDL_CreateWindow("", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!probe)
    return false;
  const bool has_gl = (SDL_GetWindowFlags(probe) & SDL_WINDOW_OPENGL) != 0u;
  SDL_GLContext ctx = has_gl ? SDL_GL_CreateContext(probe) : nullptr;
  if (ctx)
    SDL_GL_DestroyContext(ctx);
  SDL_DestroyWindow(probe);
  return ctx != nullptr;
#endif
}

} // namespace pb::platform
