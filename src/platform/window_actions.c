// SPDX-License-Identifier: AGPL-3.0-only
// window_actions.c: implements CSD window controls, title, system cursors,
// and clipboard writes via SDL3.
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
#if !defined(__ANDROID__)
  SDL_Window *win = primary_window();
  if (win)
    SDL_MinimizeWindow(win);
#endif
}

void pb_window_toggle_maximize(void) {
#if !defined(__ANDROID__)
  SDL_Window *win = primary_window();
  if (!win)
    return;
  if ((SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0)
    SDL_RestoreWindow(win);
  else
    SDL_MaximizeWindow(win);
#endif
}

void pb_window_request_close(void) {
  SDL_Event ev;
  SDL_zero(ev);
  ev.type = SDL_EVENT_QUIT;
  SDL_PushEvent(&ev);
}

void pb_window_set_title(const char *utf8) {
  if (!utf8)
    return;
  SDL_Window *win = primary_window();
  if (win)
    SDL_SetWindowTitle(win, utf8);
}

#if !defined(__ANDROID__)
static SDL_Cursor *g_cursors[12] = {NULL};
static int g_active_cursor = -1;

static SDL_SystemCursor sdl_cursor_for(int kind) {
  switch (kind) {
  case PB_CURSOR_POINTER: return SDL_SYSTEM_CURSOR_POINTER;
  case PB_CURSOR_TEXT: return SDL_SYSTEM_CURSOR_TEXT;
  case PB_CURSOR_WAIT: return SDL_SYSTEM_CURSOR_WAIT;
  case PB_CURSOR_PROGRESS: return SDL_SYSTEM_CURSOR_PROGRESS;
  case PB_CURSOR_CROSSHAIR: return SDL_SYSTEM_CURSOR_CROSSHAIR;
  case PB_CURSOR_MOVE: return SDL_SYSTEM_CURSOR_MOVE;
  case PB_CURSOR_EW_RESIZE: return SDL_SYSTEM_CURSOR_EW_RESIZE;
  case PB_CURSOR_NS_RESIZE: return SDL_SYSTEM_CURSOR_NS_RESIZE;
  case PB_CURSOR_NWSE_RESIZE: return SDL_SYSTEM_CURSOR_NWSE_RESIZE;
  case PB_CURSOR_NESW_RESIZE: return SDL_SYSTEM_CURSOR_NESW_RESIZE;
  case PB_CURSOR_NOT_ALLOWED: return SDL_SYSTEM_CURSOR_NOT_ALLOWED;
  case PB_CURSOR_DEFAULT:
  default: return SDL_SYSTEM_CURSOR_DEFAULT;
  }
}
#endif

void pb_window_set_cursor(int cursor_kind) {
#if defined(__ANDROID__)
  (void)cursor_kind;
#else
  if (cursor_kind < 0 || cursor_kind >= 12)
    cursor_kind = PB_CURSOR_DEFAULT;
  if (cursor_kind == g_active_cursor)
    return;
  if (!g_cursors[cursor_kind])
    g_cursors[cursor_kind] = SDL_CreateSystemCursor(sdl_cursor_for(cursor_kind));
  if (g_cursors[cursor_kind]) {
    SDL_SetCursor(g_cursors[cursor_kind]);
    g_active_cursor = cursor_kind;
  }
#endif
}

void pb_clipboard_set_text(const char *utf8) {
  if (utf8)
    SDL_SetClipboardText(utf8);
}
