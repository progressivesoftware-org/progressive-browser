// SPDX-License-Identifier: AGPL-3.0-only
// window_actions.c: implements CSD window controls and clipboard writes via SDL3.
#include "platform/window_actions.h"

#include <SDL3/SDL.h>

static SDL_Window *primary_window(void) {
  int count = 0;
  SDL_Window **wins = SDL_GetWindows(&count);
  SDL_Window *first = (wins && count > 0) ? wins[0] : NULL;
  SDL_free(wins);
  return first;
}

void pb_window_minimize(void) {
  SDL_Window *win = primary_window();
  if (win)
    SDL_MinimizeWindow(win);
}

void pb_window_toggle_maximize(void) {
  SDL_Window *win = primary_window();
  if (!win)
    return;
  if ((SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0)
    SDL_RestoreWindow(win);
  else
    SDL_MaximizeWindow(win);
}

void pb_window_request_close(void) {
  SDL_Event ev;
  SDL_zero(ev);
  ev.type = SDL_EVENT_QUIT;
  SDL_PushEvent(&ev);
}

void pb_clipboard_set_text(const char *utf8) {
  if (utf8)
    SDL_SetClipboardText(utf8);
}
