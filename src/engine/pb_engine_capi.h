// SPDX-License-Identifier: AGPL-3.0-only
// pb_engine_capi.h: narrow C ABI separating the C++26/skiff UI shell from the
// Chromium engine backend (CEF OSR in Stage 1a, custom ungoogled content/ in
// Stage 1b). Keeping this boundary pure C avoids any libc++/libstdc++ ABI
// collision with upstream Chromium/CEF binaries.
#ifndef PB_ENGINE_CAPI_H
#define PB_ENGINE_CAPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pb_engine_tab pb_engine_tab;

typedef struct pb_engine_tab_state {
  uint64_t frame_rev;
  int width;
  int height;
  int loading;
  int can_go_back;
  int can_go_forward;
  int find_count;
  int find_active;
  int cursor_type;
  int blocked_trackers;
  int blocked_images;
  int blocked_popups;
  int https_upgrades;
  int blocked_local_requests;
  int stripped_tracking_params;
  int librejs_free_scripts;
  int librejs_blocked_scripts;
  uint64_t favicon_rev;
  int favicon_w;
  int favicon_h;
  uint64_t context_menu_rev;
  int ctx_x;
  int ctx_y;
  int ctx_is_editable;
  int ctx_has_selection;
  uint64_t popup_rev;
  char title[512];
  char url[2048];
  char status[512];
  char ctx_link_url[2048];
  char ctx_selection[512];
  char popup_url[2048];
  char tls_version[32];
  char tls_cipher[64];
  char tls_subject[128];
  char tls_issuer[128];
  char tls_fingerprint[96];
} pb_engine_tab_state;

typedef struct pb_engine_download_info {
  uint32_t id;
  int percent;
  int in_progress;
  int complete;
  int canceled;
  int64_t received_bytes;
  int64_t total_bytes;
  char filename[256];
  char full_path[1024];
  char url[2048];
} pb_engine_download_info;

typedef struct pb_engine_ext_info {
  char uuid[64];
  char gecko_id[192];
  char name[256];
  char version[64];
  char description[512];
  char action_title[256];
  char popup_url[512];
  char options_url[512];
  char badge_text[32];
  char badge_color[32];
  int manifest_version;
  int enabled;
  int bg_running;
  int content_script_count;
  int webrequest_hook_count;
  int dnr_rule_count;
  int blocked_count;
  int menu_count;
  int dynamic_cs_count;
  int filter_count;
  int icon_w;
  int icon_h;
  uint64_t icon_rev;
} pb_engine_ext_info;

typedef struct pb_engine_ext_menu_item {
  char ext_uuid[64];
  char ext_name[128];
  char menu_id[128];
  char title[256];
  char contexts[128]; // comma-separated: all,page,link,selection,editable,image
} pb_engine_ext_menu_item;

typedef struct pb_engine_policy {
  int tracking_protection; // 0=off, 1=standard, 2=strict, 3=custom
  int block_tracking_content;
  int https_only;
  int send_dnt;
  int send_gpc;
  int trim_referer; // 0=default, 1=strict cross-origin, 2=strip all
  int block_third_party_cookies;
  int block_hyperlink_auditing;
  int javascript_enabled;
  int webrtc_disable_non_proxied_udp;
  int block_popups;
  int downloads_always_ask;
  char downloads_dir[1024];
  char default_font_family[64];
  int default_font_size;
  char font_serif[64];
  char font_sans[64];
  char font_monospace[64];
  int font_monospace_size;
  int font_min_size;
  char accept_languages[128];
  int spellcheck_enabled;
  int caret_browsing;
  int smooth_scroll;
  int proxy_mode; // 0=direct, 1=auto_detect, 2=system, 3=fixed_servers, 4=pac_script
  char proxy_server[512];
  char proxy_pac_url[512];
  char proxy_bypass_list[512];
  int doh_mode; // 0=off, 1=default/automatic, 2=increased/automatic, 3=max/secure
  char doh_template[256];
  int perm_geolocation;   // 1=allow, 2=block, 3=ask
  int perm_camera;        // 1=allow, 2=block, 3=ask
  int perm_microphone;    // 1=allow, 2=block, 3=ask
  int perm_notifications; // 1=allow, 2=block, 3=ask
  int perm_autoplay;      // 0=allow, 1=block audio, 2=block audio+video
  int perm_clipboard;     // 1=allow, 2=block, 3=ask
  int isolate_nss_certdb; // 1=use <profile>/nssdb (or none in ephemeral), 0=host
  int fp_resist_fingerprinting;
  int fp_canvas_noise;
  int fp_webgl_mask;
  int fp_audio_noise;
  int fp_cap_hardware;
  int fp_spoof_timezone_utc;
  int image_block_all;
  int image_block_webp;
  int image_block_avif;
  int image_block_gif;
  int image_block_svg;
  int image_block_png;
  int image_block_jpeg;
  int image_block_bmp_ico;
  int image_filter_strip_accept;
  char image_blocked_extensions[512];
  // Block 1 Chromium Network Critique Hardening (#1 - #5)
  int block_local_network_access; // #1: block public -> loopback/RFC1918/0.0.0.0
  int block_speculation_prefetch; // #2: block prefetch/prerender/NEL/Report-To
  int harden_tls_hsts_altsvc;     // #3: disable TLS resumption & Alt-Svc/QUIC leaks
  int proxy_fail_closed;          // #4: forbid UDP/QUIC & direct fallback when proxied
  int strip_tracking_params;      // #5: strip fbclid/gclid/yclid/utm_* & unwrap redirects
  int block_bounce_tracking;      // #5: clear state of bounce-tracker intermediaries
  char container_proxy_personal[512]; // #4: optional per-container proxy rule
  char container_proxy_work[512];
  char container_proxy_banking[512];
  char container_proxy_shopping[512];
  // Block 4 Local Privacy, Forensics & Service Workers (#16 - #18)
  int ephemeral_engine_cache;     // #16: zero disk HTTP/GPU/storage caches
  int sqlite_secure_delete;       // #17: enforce PRAGMA secure_delete=ON + WAL truncate
  int block_service_workers;      // #18: default-deny ServiceWorker registration
  // Block 5 Engine Security, Sandboxing & Resource Control (#19 - #22)
  int jit_default_disabled;       // #19: default-jitless unless host in jit_allowlist
  int webgl_default_disabled;     // #19: default-deny WebGL1/2 unless host in webgl_allowlist
  char jit_allowlist[512];        // #19: comma-separated trusted domains allowed V8 JIT/WASM
  char webgl_allowlist[512];      // #19: comma-separated trusted domains allowed WebGL
  int matrix_firewall_enabled;    // #22: built-in 1st/3rd-party x resource-type matrix blocker
  uint32_t matrix_block_mask;     // #22: PB_MATRIX_* bitmask
  char matrix_allowlist[512];     // #22: comma-separated trusted target/origin domains
  int freeze_background_tabs;     // #22: hide & freeze idle background tabs to cut RAM/CPU
  // Wave 2 Hardening (#23 - #40): Hidden channels, OS bounds, Offline & Audit
  int block_compression_dict;     // #23: strip Use-As-Dictionary / Available-Dictionary
  int strip_auth_on_redirect;     // #24: strip Authorization on cross-origin 3xx redirects
  int block_csp_reports;          // #26: block application/csp-report & reports+json beacons
  int block_origin_trials;        // #34: strip Origin-Trial & X-Client-Data headers
  int block_external_protocols;   // #38: default-deny non-web external URI schemes
  int block_mixed_content;        // #38: block passive http:// subresources on https:// pages
  int offline_mode;               // #39: strict browser-wide network kill-switch
  int container_auto_purge;       // #39: auto-clear container cookies when its last tab closes
  int force_nosniff;              // #40: enforce X-Content-Type-Options: nosniff on responses
  // Wave 3 Hardening (#41 - #56): Isolation, DNS rebinding, IPv6, WebRTC, ETag & Anti-Phishing
  int webrtc_hard_disable;        // #50: hard kill-switch for RTCPeerConnection
  int disable_ipv6;               // #45: strict IPv4-only mode to stop IPv6 leaks over IPv4 VPNs
  int block_dns_rebinding;        // #45: socket-level check blocking public hosts resolving to LAN/loopback
  int block_storage_access_api;   // #43: default-deny document.requestStorageAccess()
  int block_clipboard_read;       // #55: default-deny Async Clipboard read()/readText()
  int strip_3p_etag;              // #56: strip ETag/If-None-Match/If-Modified-Since on 3P subresources
  int enforce_coop_same_origin;   // #56: inject Cross-Origin-Opener-Policy: same-origin on main frames
  int block_url_credentials;      // #52: block user:pass@host phishing URLs & strip BiDi/RLO filenames
  // Wave 4 Hardening (#57 - #70): TLS 1.3-only, Cookie TTL, SAB/WASM, Preload, Mixed Forms, OS Hygiene
  int tls_min_1_3;                // #59: enforce strict TLS 1.3-only (reject TLS 1.2)
  int cookie_max_days;            // #61: max persistent cookie TTL in days (default 7; 0=session-only)
  int disable_shared_array_buffer;// #65: block SharedArrayBuffer even under COOP/COEP
  int disable_wasm_simd_gc;       // #65: disable WASM SIMD & GC V8 extensions (--no-wasm-simd --no-wasm-gc)
  int disable_media_preload;      // #66: force HTMLMediaElement preload=none before user Play
  int block_mixed_forms;          // #67: hard-block HTTPS->HTTP mixed-content form submissions
  int mask_os_window_title;       // #68: hide active page title from X11/Wayland _NET_WM_NAME & D-Bus
  int v8_max_heap_mb;             // #70: V8 max-old-space-size ceiling in MiB (0=unbounded, default 1024)
  // Wave 5 Hardening (#71 - #84): Referrer Clamp, CodeCache/Quota, MediaCapture, PointerLock, BackHijack, Paste/Fonts/CSP
  int disallow_cross_site_referrer_relax; // #72: prevent site unsafe-url / downgrade referrer override
  int disable_disk_code_cache;            // #74: block plaintext V8 JS/WASM disk Code Cache & GPU shader cache
  int storage_quota_cap_mb;               // #75: cap IndexedDB/CacheStorage pool in MiB (default 512; 0=unbounded)
  int disable_media_capture_stream;       // #77: gate MediaRecorder & canvas.captureStream()
  int disable_pointer_lock;               // #78: default-deny Pointer Lock API
  int block_back_hijack_beforeunload;     // #79: downgrade unactivated pushState & suppress beforeunload traps
  int force_allow_paste;                  // #80: stop websites cancelling Ctrl+V / password-manager paste
  int force_context_menu;                 // #80: opt-in prevent sites blocking right-click context menu
  int remote_fonts_mode;                  // #81: 0=allow all, 1=first-party only (default), 2=block all remote fonts
  int inject_upgrade_insecure_requests;   // #83: send Upgrade-Insecure-Requests: 1 on HTTP/HTTPS requests
  int inject_baseline_csp;                // #83: inject defensive baseline CSP when server omits CSP
  // Wave 6 Hardening (#85 - #98): Link/WS-Deflate/PAC, Online, EME, CookieStore, CrossTab, Fullscreen, VideoPiP
  int strip_http_link_preload;            // #87: strip HTTP Link: speculative preconnect/preload response headers
  int disable_ws_deflate;                 // #88: disable WebSocket permessage-deflate (CRIME/BREACH)
  int strip_pac_url_path;                 // #89: strip path/query from HTTP/WS URLs passed to PAC scripts
  int spoof_navigator_online;             // #93: report constant navigator.onLine=true (Tor/Mullvad parity)
  int disable_eme;                        // #94: default-deny Encrypted Media Extensions (EME) probing
  int disable_cookie_store;               // #96: default-deny async CookieStore API
  int disable_cross_tab_sync;             // #96: opt-in block on BroadcastChannel & Web Locks API
  int disable_fullscreen_api;             // #97: opt-in hard block on Fullscreen API spoofing
  int disable_video_pip;                  // #97: default-deny classic <video> Picture-in-Picture
  int librejs_mode;                       // GNU LibreJS JS license guard: 0=off, 1=audit, 2=enforce free JS
  int zoom_text_only;                     // 1=scale text size only without scaling images
  int reader_mode;                        // 1=built-in distraction-free reader mode active
  uint64_t fingerprint_seed;              // per-session/New-Identity deterministic anti-FP seed
  char profile_key_file[1024]; // optional 0600 one-shot key file for Stage 1b PosixKeyProvider
} pb_engine_policy;

// Must be called at the very start of main() before SDL3/Skia initialization.
// Returns >= 0 if this invocation was a Chromium helper subprocess that has
// finished executing, or -1 to continue launching the browser process.
int pb_engine_preinit(int argc, char **argv);

// Initializes the browser engine process. When profile_dir is non-empty,
// Chromium persists cookies, storage, and cache under <profile_dir>/engine;
// when NULL or empty, the engine runs with an ephemeral RAM-only cache.
// Returns 1 on success, 0 on fallback.
int pb_engine_init(int argc, char **argv, int software_rendering,
                   const char *profile_dir);

// Returns 1 when the engine is running with persistent on-disk profile storage.
int pb_engine_is_persistent(void);

// Shuts down the engine cleanly before process exit.
void pb_engine_shutdown(void);

// Pumps one slice of the engine's message loop on the UI thread.
void pb_engine_pump(void);

// Returns 1 when backed by a live Chromium engine, 0 for stub mode.
int pb_engine_is_live(void);

// Human-readable backend identifier.
const char *pb_engine_backend_name(void);

// Runtime capability bitmask reported by the compiled engine module.
#define PB_CAP_LIVE_WEB       (1u << 0)
#define PB_CAP_JS_ENGINE      (1u << 1)
#define PB_CAP_EXTENSIONS     (1u << 2)
#define PB_CAP_TLS            (1u << 3)
#define PB_CAP_IMAGE_FILTER   (1u << 4)
#define PB_CAP_CONTAINERS     (1u << 5)
#define PB_CAP_ANDROID_TARGET (1u << 6)
#define PB_CAP_JITLESS        (1u << 7)

typedef struct pb_engine_caps {
  uint32_t flags;
  char engine_id[32];
  char js_engine[64];
  char tls_backend[64];
} pb_engine_caps;

void pb_engine_get_caps(pb_engine_caps *out_caps);

// Copies up to max_count recent downloads into out_items; returns count copied.
int pb_engine_poll_downloads(pb_engine_download_info *out_items, int max_count);

// Applies live privacy, content, and download settings to Chromium/CEF.
void pb_engine_apply_policy(const pb_engine_policy *policy);

// Deletes cookies in the named container ("personal", "work", "banking",
// "shopping"), or across the global + all container contexts when NULL/"all".
void pb_engine_clear_cookies(const char *container_key);

// Clears HTTP/disk/memory caches without deleting user cookies or logins.
void pb_engine_clear_cache(void);

// Rotates the per-session anti-fingerprinting randomization seed (used by
// one-click New Identity / Burn Session).
void pb_engine_rotate_fingerprint_seed(void);

// Reloads native ABP/uBO/hosts filter lists (*.txt) from filters_dir and
// returns the total active rule count.
int pb_engine_reload_filters(const char *filters_dir);
int pb_engine_filter_rule_count(void);

// Live per-process privacy shield audit log (recent blocked requests).
typedef struct pb_engine_audit_entry {
  uint64_t seq;
  char reason[40];
  char host[128];
} pb_engine_audit_entry;

int pb_engine_get_audit_log(pb_engine_audit_entry *out_entries, int max_count);
void pb_engine_clear_audit_log(void);

// Tab lifecycle and navigation.
// container_key ("", "none", "personal", "work", "banking", "shopping") selects
// an isolated Chromium request context (separate cookies, cache, localStorage).
pb_engine_tab *pb_engine_tab_create(const char *url, int width, int height,
                                    const char *container_key);
void pb_engine_tab_destroy(pb_engine_tab *tab);
void pb_engine_tab_resize(pb_engine_tab *tab, int width, int height);
void pb_engine_tab_set_background(pb_engine_tab *tab, int hidden, int freeze);
void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url);
void pb_engine_tab_go_back(pb_engine_tab *tab);
void pb_engine_tab_go_forward(pb_engine_tab *tab);
void pb_engine_tab_reload(pb_engine_tab *tab);
void pb_engine_tab_stop_load(pb_engine_tab *tab);
void pb_engine_tab_copy(pb_engine_tab *tab);
void pb_engine_tab_paste(pb_engine_tab *tab);
void pb_engine_tab_select_all(pb_engine_tab *tab);
void pb_engine_tab_set_zoom(pb_engine_tab *tab, int zoom_percent);
void pb_engine_tab_find(pb_engine_tab *tab, const char *query, int forward,
                        int match_case, int find_next);
void pb_engine_tab_stop_find(pb_engine_tab *tab);

// Viewport input forwarding (viewport-local DIP coordinates).
void pb_engine_tab_mouse_move(pb_engine_tab *tab, int x, int y, int leave);
void pb_engine_tab_mouse_button(pb_engine_tab *tab, int x, int y, int button,
                                int mouse_up, int click_count);
void pb_engine_tab_mouse_wheel(pb_engine_tab *tab, int x, int y, int dx, int dy);
void pb_engine_tab_key(pb_engine_tab *tab, int windows_vk, uint32_t mods,
                       int is_down);
void pb_engine_tab_char(pb_engine_tab *tab, uint32_t codepoint);

// Reads metadata and frame revision snapshot; returns 1 if valid.
int pb_engine_tab_poll(pb_engine_tab *tab, pb_engine_tab_state *out_state);

// Copies the latest RGBA8888 pixel frame into caller buffer.
// Returns 1 if copied, 0 if no frame yet or buffer too small.
int pb_engine_tab_copy_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                            size_t dst_bytes, int *out_w, int *out_h,
                            uint64_t *out_rev);

// Copies the latest decoded tab favicon (RGBA8888 unpremul) into caller buffer.
// Returns 1 if copied, 0 if no favicon yet or buffer too small.
int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *tab, uint8_t *dst_rgba,
                                    size_t dst_bytes, int *out_w, int *out_h,
                                    uint64_t *out_rev);

// Associates the C++ shell's numeric tab_id with a Chromium tab handle so
// Firefox WebExtension tabs.* APIs can target the exact tab.
void pb_engine_tab_set_app_id(pb_engine_tab *tab, uint64_t app_tab_id);

// ---- Firefox WebExtension Runtime (PB-GeckoExt: .xpi + browser.* bridge) ---
int pb_engine_ext_install(const char *source_path, char *out_uuid,
                          size_t uuid_cap, char *out_err, size_t err_cap);
int pb_engine_ext_set_enabled(const char *uuid, int enabled);
int pb_engine_ext_remove(const char *uuid);
int pb_engine_ext_list(pb_engine_ext_info *out_items, int max_count);
int pb_engine_ext_copy_icon_rgba(const char *uuid, uint8_t *dst_rgba,
                                 size_t dst_bytes, int *out_w, int *out_h,
                                 uint64_t *out_rev);
int pb_engine_ext_list_menus(pb_engine_ext_menu_item *out_items, int max_count);
void pb_engine_ext_click_menu(const char *uuid, const char *menu_id,
                              uint64_t tab_id, const char *page_url,
                              const char *link_url, const char *selection);
void pb_engine_ext_sync_tabs(const char *tabs_json);
void pb_engine_ext_sync_bookmarks(const char *bookmarks_json);
void pb_engine_ext_sync_history(const char *history_json);
int pb_engine_ext_poll_action(char *out_json, size_t cap);
void pb_engine_ext_trigger_action(const char *uuid, uint64_t active_tab_id);

// Live CEF-rendered Firefox Extension Popup OSR viewport.
int pb_engine_ext_popup_open(const char *uuid, int width, int height);
void pb_engine_ext_popup_close(void);
int pb_engine_ext_popup_poll(int *out_w, int *out_h, uint64_t *out_rev);
int pb_engine_ext_popup_copy_rgba(uint8_t *dst_rgba, size_t dst_bytes,
                                  int *out_w, int *out_h, uint64_t *out_rev);
void pb_engine_ext_popup_mouse_move(int x, int y, int leave);
void pb_engine_ext_popup_mouse_button(int x, int y, int button, int mouse_up,
                                      int click_count);
void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy);
void pb_engine_ext_popup_key(int windows_vk, uint32_t mods, int is_down);
void pb_engine_ext_popup_char(uint32_t codepoint);

#ifdef __cplusplus
}
#endif

#endif // PB_ENGINE_CAPI_H
