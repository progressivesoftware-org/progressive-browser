// SPDX-License-Identifier: AGPL-3.0-only
// main_android.cc: pure-FOSS Android NativeActivity entry point for
// Progressive Browser via j4niwzis/SDL's native-activity bridge.
#include "android_runtime.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_nativeactivity.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <exception>
#include <string>
#include <thread>
#include <utility>

int pb_main(int argc, char **argv);

namespace {

void stderr_to_logcat() {
  static bool done = false;
  if (std::exchange(done, true))
    return;
  int ends[2];
  if (pipe(ends) != 0)
    return;
  (void)fcntl(ends[1], F_SETPIPE_SZ, 1 << 20);
  if (dup2(ends[1], STDERR_FILENO) < 0) {
    close(ends[0]);
    close(ends[1]);
    return;
  }
  close(ends[1]);
  std::setvbuf(stderr, nullptr, _IONBF, 0);
  std::thread([from = ends[0]] {
    std::string pending;
    char chunk[1024];
    for (;;) {
      const ssize_t got = read(from, chunk, sizeof(chunk));
      if (got <= 0)
        return;
      pending.append(chunk, static_cast<std::size_t>(got));
      for (std::size_t end; (end = pending.find('\n')) != std::string::npos;
           pending.erase(0, end + 1)) {
        pending[end] = '\0';
        __android_log_write(ANDROID_LOG_INFO, "progressive-browser",
                            pending.c_str());
      }
      if (pending.size() > 3000) {
        __android_log_write(ANDROID_LOG_INFO, "progressive-browser",
                            pending.c_str());
        pending.clear();
      }
    }
  }).detach();
}

int run_android(int argc, char **argv) {
  stderr_to_logcat();
  try {
    if (!pb_android_initialize()) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Android storage initialization failed");
      return 1;
    }
    return pb_main(argc, argv);
  } catch (const std::exception &error) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "progressive-browser: %s",
                 error.what());
    return 1;
  }
}

} // namespace

extern "C" __attribute__((visibility("default"))) void
ANativeActivity_onCreate(ANativeActivity *activity, void *saved, size_t size) {
  SDL_AndroidNativeActivity(activity, saved, size, run_android);
}
