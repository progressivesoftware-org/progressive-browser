// SPDX-License-Identifier: AGPL-3.0-only
// window_actions.c: implements CSD window controls, title, system cursors,
// and clipboard writes via SDL3.
#include "platform/window_actions.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>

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

static atomic_int g_mobile_hooks_installed = 0;
static atomic_int g_bg_flush_pending = 0;
static atomic_int g_android_back_pending = 0;
static atomic_int g_pinch_zoom_steps = 0;

// Lightweight 2-finger pinch tracker (normalized 0..1 SDL touch coordinates).
typedef struct pb_touch_pt {
  int active;
  SDL_FingerID id;
  float x;
  float y;
} pb_touch_pt;

static pb_touch_pt g_fingers[2] = {{0}, {0}};
static float g_pinch_anchor_dist2 = 0.0f;

static bool SDLCALL pb_mobile_event_watch(void *userdata, SDL_Event *ev) {
  (void)userdata;
  if (!ev)
    return true;
  switch (ev->type) {
  case SDL_EVENT_WILL_ENTER_BACKGROUND:
  case SDL_EVENT_DID_ENTER_BACKGROUND:
  case SDL_EVENT_LOW_MEMORY:
    atomic_store(&g_bg_flush_pending, 1);
    break;
  case SDL_EVENT_KEY_DOWN:
    if (ev->key.scancode == SDL_SCANCODE_AC_BACK) {
      atomic_store(&g_android_back_pending, 1);
    }
    break;
  case SDL_EVENT_FINGER_DOWN: {
    for (int i = 0; i < 2; ++i) {
      if (!g_fingers[i].active) {
        g_fingers[i].active = 1;
        g_fingers[i].id = ev->tfinger.fingerID;
        g_fingers[i].x = ev->tfinger.x;
        g_fingers[i].y = ev->tfinger.y;
        break;
      }
    }
    if (g_fingers[0].active && g_fingers[1].active) {
      float dx = g_fingers[0].x - g_fingers[1].x;
      float dy = g_fingers[0].y - g_fingers[1].y;
      g_pinch_anchor_dist2 = dx * dx + dy * dy;
    }
    break;
  }
  case SDL_EVENT_FINGER_UP:
#ifdef SDL_EVENT_FINGER_CANCELED
  case SDL_EVENT_FINGER_CANCELED:
#endif
  {
    for (int i = 0; i < 2; ++i) {
      if (g_fingers[i].active && g_fingers[i].id == ev->tfinger.fingerID) {
        g_fingers[i].active = 0;
      }
    }
    g_pinch_anchor_dist2 = 0.0f;
    break;
  }
  case SDL_EVENT_FINGER_MOTION: {
    for (int i = 0; i < 2; ++i) {
      if (g_fingers[i].active && g_fingers[i].id == ev->tfinger.fingerID) {
        g_fingers[i].x = ev->tfinger.x;
        g_fingers[i].y = ev->tfinger.y;
      }
    }
    if (g_fingers[0].active && g_fingers[1].active && g_pinch_anchor_dist2 > 0.002f) {
      float dx = g_fingers[0].x - g_fingers[1].x;
      float dy = g_fingers[0].y - g_fingers[1].y;
      float dist2 = dx * dx + dy * dy;
      if (dist2 >= g_pinch_anchor_dist2 * 1.25f) {
        atomic_fetch_add(&g_pinch_zoom_steps, 1);
        g_pinch_anchor_dist2 = dist2;
      } else if (dist2 <= g_pinch_anchor_dist2 * 0.78f && dist2 > 0.002f) {
        atomic_fetch_sub(&g_pinch_zoom_steps, 1);
        g_pinch_anchor_dist2 = dist2;
      }
    }
    break;
  }
  default:
    break;
  }
  return true;
}

void pb_platform_install_mobile_hooks(void) {
  int expected = 0;
  if (atomic_compare_exchange_strong(&g_mobile_hooks_installed, &expected, 1)) {
    SDL_AddEventWatch(pb_mobile_event_watch, NULL);
  }
}

int pb_platform_consume_bg_flush(void) {
  return atomic_exchange(&g_bg_flush_pending, 0);
}

int pb_platform_consume_android_back(void) {
  return atomic_exchange(&g_android_back_pending, 0);
}

int pb_platform_consume_pinch_steps(void) {
  return atomic_exchange(&g_pinch_zoom_steps, 0);
}

void pb_platform_set_text_input(int active) {
#if defined(__ANDROID__)
  SDL_Window *win = primary_window();
  if (!win)
    return;
  if (active) {
    if (!SDL_TextInputActive(win))
      SDL_StartTextInput(win);
  } else {
    if (SDL_TextInputActive(win))
      SDL_StopTextInput(win);
  }
#else
  (void)active;
#endif
}

void pb_platform_get_safe_insets(float logical_h, float *out_top,
                                 float *out_bottom) {
  if (out_top)
    *out_top = 0.0f;
  if (out_bottom)
    *out_bottom = 0.0f;
#if defined(__ANDROID__)
  SDL_Window *win = primary_window();
  if (!win || logical_h <= 1.0f)
    return;
  int win_w = 0, win_h = 0;
  SDL_Rect safe;
  SDL_zero(safe);
  if (SDL_GetWindowSize(win, &win_w, &win_h) && win_h > 0 &&
      SDL_GetWindowSafeArea(win, &safe) && safe.h > 0) {
    const float scale = logical_h / (float)win_h;
    float top = (safe.y > 0 ? (float)safe.y : 0.0f) * scale;
    float bottom = (float)(win_h - (safe.y + safe.h)) * scale;
    if (bottom < 0.0f)
      bottom = 0.0f;
    // Clamp sanity bounds in case a driver reports bogus insets.
    if (top > logical_h * 0.25f)
      top = 0.0f;
    if (bottom > logical_h * 0.25f)
      bottom = 0.0f;
    if (out_top)
      *out_top = top;
    if (out_bottom)
      *out_bottom = bottom;
  }
#else
  (void)logical_h;
#endif
}
