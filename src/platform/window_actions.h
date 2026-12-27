// SPDX-License-Identifier: AGPL-3.0-only
// window_actions.h: pure-C bridge to SDL3 window management (CSD minimize /
// maximize / close, window title, system cursors) and clipboard.
#ifndef PB_WINDOW_ACTIONS_H
#define PB_WINDOW_ACTIONS_H

#ifdef __cplusplus
extern "C" {
#endif

// Cursor types aligned with pb_engine_capi.h cursor_type values.
enum pb_cursor_kind {
  PB_CURSOR_DEFAULT = 0,
  PB_CURSOR_POINTER = 1,
  PB_CURSOR_TEXT = 2,
  PB_CURSOR_WAIT = 3,
  PB_CURSOR_PROGRESS = 4,
  PB_CURSOR_CROSSHAIR = 5,
  PB_CURSOR_MOVE = 6,
  PB_CURSOR_EW_RESIZE = 7,
  PB_CURSOR_NS_RESIZE = 8,
  PB_CURSOR_NWSE_RESIZE = 9,
  PB_CURSOR_NESW_RESIZE = 10,
  PB_CURSOR_NOT_ALLOWED = 11,
};

void pb_window_minimize(void);
void pb_window_toggle_maximize(void);
void pb_window_request_close(void);
void pb_window_set_title(const char *utf8);
void pb_window_set_cursor(int cursor_kind);
void pb_clipboard_set_text(const char *utf8);

// Cross-platform SDL3 mobile/Android lifecycle, Back gesture, pinch-to-zoom,
// software keyboard (IME), and notch/edge-to-edge safe-area hooks.
void pb_platform_install_mobile_hooks(void);
int pb_platform_consume_bg_flush(void);
int pb_platform_consume_android_back(void);
int pb_platform_consume_pinch_steps(void);
void pb_platform_set_text_input(int active);
void pb_platform_get_safe_insets(float logical_h, float *out_top,
                                 float *out_bottom);

#ifdef __cplusplus
}
#endif

#endif // PB_WINDOW_ACTIONS_H
