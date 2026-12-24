// SPDX-License-Identifier: AGPL-3.0-only
// pb.platform.drawn: probes whether an OpenGL context is available before
// opening the SDL3 window so headless environments fall back cleanly to Skia
// software rasterization.
module;
#include <SDL3/SDL.h>
#include <cstring>
#include <unistd.h>

export module pb.platform.drawn;

import std;

export namespace pb::platform {

[[nodiscard]] inline bool cef_angle_egl_colocated() {
  char exe_path[4096] = {};
  const ssize_t len = ::readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if (len <= 0)
    return false;
  exe_path[len] = '\0';
  const std::filesystem::path dir = std::filesystem::path(exe_path).parent_path();
  std::error_code ec;
  return std::filesystem::exists(dir / "libEGL.so", ec);
}

[[nodiscard]] bool gpu_can_be_had() {
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
  return true;
#else
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    return false;
  // On Linux Wayland, Chromium/CEF ships ANGLE's libEGL.so beside the binary
  // (RPATH=$ORIGIN), which collides with Mesa EGL during Skia's
  // GrGLMakeAssembledGLInterface() probe. Fall back cleanly to Skia software
  // rasterization unless the user explicitly overrides with --gpu.
  const char *driver = SDL_GetCurrentVideoDriver();
  if (driver && std::strcmp(driver, "wayland") == 0 &&
      cef_angle_egl_colocated()) {
    return false;
  }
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
