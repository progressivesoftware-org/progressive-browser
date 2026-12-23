// SPDX-License-Identifier: AGPL-3.0-only
// window_actions.h: pure-C bridge to SDL3 window management (CSD minimize /
// maximize / close) and system clipboard without C++26 module header pollution.
#ifndef PB_WINDOW_ACTIONS_H
#define PB_WINDOW_ACTIONS_H

#ifdef __cplusplus
extern "C" {
#endif

void pb_window_minimize(void);
void pb_window_toggle_maximize(void);
void pb_window_request_close(void);
void pb_clipboard_set_text(const char *utf8);

#ifdef __cplusplus
}
#endif

#endif // PB_WINDOW_ACTIONS_H
