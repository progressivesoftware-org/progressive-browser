// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_capi.cc: exports Progressive Browser's pure-C11 pb_engine_capi.h
// ABI directly over Chromium //content/ (full, trimmed, or hardened-no-jit)
// for both Desktop Linux and Android.
#include "pb_content_embedder.h"
#include "pb_ext_content.h"
#include "pb_net_guard.h"
#include "pb_page_inject.h"
#include "pb_sha256.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/app/content_main.h"
#include "content/public/app/content_main_runner.h"
#include "content/public/browser/browsing_data_remover.h"
#include "content/public/browser/host_zoom_map.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/ssl_status.h"
#include "content/public/browser/storage_partition_config.h"
#include "net/cert/x509_certificate.h"
#include "net/ssl/ssl_connection_status_flags.h"
#include "third_party/boringssl/src/include/openssl/pool.h"
#include "content/public/common/isolated_world_ids.h"
#include "content/public/common/referrer.h"
#include "content/public/common/stop_find_action.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "third_party/blink/public/common/page/page_zoom.h"
#include "third_party/blink/public/mojom/frame/find_in_page.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"

#if defined(USE_AURA)
#include "ui/aura/screen_ozone.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#include "ui/display/screen.h"
#include "ui/platform_window/platform_window_init_properties.h"
#endif

#if defined(__ANDROID__)
#include <jni.h>
#include "base/file_descriptor_store.h"
#include "base/files/file.h"
#include "base/files/scoped_file.h"
#include "base/i18n/icu_util.h"
#include "base/posix/global_descriptors.h"
#include "content/public/common/content_descriptor_keys.h"
#endif

#ifndef PB_CONTENT_PROFILE_NAME
#define PB_CONTENT_PROFILE_NAME "full"
#endif

namespace pb_content {

#if defined(__ANDROID__)
// Pure-FOSS Android APKs ship no Chromium Java classes, therefore
// base::android::OpenApkAsset() (JNI into org.chromium.base.ApkAssets) must be
// avoided for icudtl.dat and the V8 startup snapshot. The Android runtime
// extracts those APK assets to app-private storage and exports
// PB_ANDROID_ASSETS_DIR; here they are handed to ICU and to content's snapshot
// loader as real file descriptors before ContentMainRunner::Initialize() runs.
void InstallAndroidEngineAssets() {
  const char *dir = std::getenv("PB_ANDROID_ASSETS_DIR");
  if (!dir || dir[0] == '\0')
    return;
  const base::FilePath root(dir);

  // 1. ICU data tables: marking them as mapped makes Chromium's later
  //    base::i18n::InitializeICU() a successful no-op.
  base::File icu(root.AppendASCII("icudtl.dat"),
                 base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (icu.IsValid()) {
    (void)base::i18n::InitializeICUWithFileDescriptor(
        icu.TakePlatformFile(), base::MemoryMappedFile::Region::kWholeFile);
  }

  // 2. V8 startup snapshot: content::LoadV8SnapshotFile() consumes the store
  //    descriptor before falling back to APK assets.
  const auto register_snapshot = [&root](const char *file, const char *key) {
    base::File snapshot(root.AppendASCII(file),
                        base::File::FLAG_OPEN | base::File::FLAG_READ);
    if (!snapshot.IsValid())
      return false;
    base::FileDescriptorStore::GetInstance().Set(
        key, base::ScopedFD(snapshot.TakePlatformFile()),
        base::MemoryMappedFile::Region::kWholeFile);
    return true;
  };
#if defined(__LP64__)
  register_snapshot("snapshot_blob_64.bin",
                    content::kV8Snapshot64DataDescriptor);
#else
  register_snapshot("snapshot_blob_32.bin",
                    content::kV8Snapshot32DataDescriptor);
#endif
}
#endif // defined(__ANDROID__)

namespace {

std::mutex &PolicyMutex() {
  // Heap-allocated leaky mutex avoids both -Wexit-time-destructors on Android
  // Bionic and base::NoDestructor's trivial-destructor static_assert on Linux.
  static std::mutex *const mu = new std::mutex();
  return *mu;
}

pb_engine_policy g_policy = {
    .tracking_protection = 1,
    .block_tracking_content = 1,
    .https_only = 0,
    .send_dnt = 1,
    .send_gpc = 1,
    .trim_referer = 1,
    .block_third_party_cookies = 1,
    .block_hyperlink_auditing = 1,
    .javascript_enabled = 1,
    .webrtc_disable_non_proxied_udp = 1,
    .block_popups = 1,
    .fp_resist_fingerprinting = 1,
    .fp_canvas_noise = 1,
    .fp_webgl_mask = 1,
    .fp_audio_noise = 1,
    .fp_cap_hardware = 1,
    .image_filter_strip_accept = 1,
    .block_local_network_access = 1,
    .block_speculation_prefetch = 1,
    .harden_tls_hsts_altsvc = 1,
    .proxy_fail_closed = 1,
    .strip_tracking_params = 1,
    .block_bounce_tracking = 1,
    .ephemeral_engine_cache = 0,
    .sqlite_secure_delete = 1,
    .block_service_workers = 1,
    .jit_default_disabled = 0,
    .webgl_default_disabled = 0,
    .matrix_firewall_enabled = 0,
    .matrix_block_mask = PB_MATRIX_DEFAULT_MASK,
    .freeze_background_tabs = 1,
    .block_compression_dict = 1,
    .strip_auth_on_redirect = 1,
    .block_csp_reports = 1,
    .block_origin_trials = 1,
    .block_external_protocols = 1,
    .block_mixed_content = 1,
    .offline_mode = 0,
    .container_auto_purge = 0,
    .force_nosniff = 1,
    .webrtc_hard_disable = 0,
    .disable_ipv6 = 0,
    .block_dns_rebinding = 1,
    .block_storage_access_api = 1,
    .block_clipboard_read = 1,
    .strip_3p_etag = 1,
    .enforce_coop_same_origin = 0,
    .block_url_credentials = 1,
    .tls_min_1_3 = 0,
    .cookie_max_days = 7,
    .disable_shared_array_buffer = 1,
    .disable_wasm_simd_gc = 0,
    .disable_media_preload = 1,
    .block_mixed_forms = 1,
    .mask_os_window_title = 1,
    .v8_max_heap_mb = 1024,
    .disallow_cross_site_referrer_relax = 1,
    .disable_disk_code_cache = 1,
    .storage_quota_cap_mb = 512,
    .disable_media_capture_stream = 1,
    .disable_pointer_lock = 1,
    .block_back_hijack_beforeunload = 1,
    .force_allow_paste = 1,
    .force_context_menu = 0,
    .remote_fonts_mode = 1,
    .inject_upgrade_insecure_requests = 1,
    .inject_baseline_csp = 1,
    .strip_http_link_preload = 1,
    .disable_ws_deflate = 1,
    .strip_pac_url_path = 1,
    .spoof_navigator_online = 1,
    .disable_eme = 1,
    .disable_cookie_store = 1,
    .disable_cross_tab_sync = 0,
    .disable_fullscreen_api = 0,
    .disable_video_pip = 1,
};

char g_pending_partition_container[64] = {};

PbContentMainDelegate *g_delegate = nullptr;
content::ContentMainRunner *g_runner = nullptr;
PbBrowserContext *g_context = nullptr;
#if defined(USE_AURA)
aura::ScreenOzone *g_screen = nullptr;
#endif
bool g_initialized = false;
bool g_persistent = false;

void CopyStr(char *dst, size_t cap, const std::string &src) {
  if (!dst || cap == 0)
    return;
  const size_t n = std::min(src.size(), cap - 1);
  if (n > 0)
    std::memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

int ToBlinkModifiers(uint32_t mods) {
  int out = 0;
  if (mods & (1u << 1)) out |= blink::WebInputEvent::kShiftKey;
  if (mods & (1u << 2)) out |= blink::WebInputEvent::kControlKey;
  if (mods & (1u << 3)) out |= blink::WebInputEvent::kAltKey;
  if (mods & (1u << 7)) out |= blink::WebInputEvent::kMetaKey;
  return out;
}

} // namespace

pb_engine_policy SnapshotPolicy() {
  std::lock_guard<std::mutex> lock(PolicyMutex());
  return g_policy;
}

void StorePolicy(const pb_engine_policy &policy) {
  std::lock_guard<std::mutex> lock(PolicyMutex());
  g_policy = policy;
}

void SetPendingPartitionContainer(const std::string &container_key) {
  std::lock_guard<std::mutex> lock(PolicyMutex());
  CopyStr(g_pending_partition_container, sizeof(g_pending_partition_container),
          container_key);
}

std::string ConsumePendingPartitionContainer() {
  std::lock_guard<std::mutex> lock(PolicyMutex());
  std::string out(g_pending_partition_container);
  g_pending_partition_container[0] = '\0';
  return out;
}

// ---- PbContentTab ----------------------------------------------------------

PbContentTab::PbContentTab(content::BrowserContext *ctx, const std::string &url,
                           int width, int height,
                           const std::string &container_key)
    : container_key_(container_key),
      width_(std::max(1, width)),
      height_(std::max(1, height)) {
  content::WebContents::CreateParams params(ctx);
  if (!container_key.empty() && container_key != "none") {
    SetPendingPartitionContainer(container_key);
    const auto sp_cfg = content::StoragePartitionConfig::Create(
        ctx, "pb-container", container_key, ctx->IsOffTheRecord());
    params.site_instance =
        content::SiteInstance::CreateForFixedStoragePartition(
            ctx, GURL(url), sp_cfg);
  }
  web_contents_ = content::WebContents::Create(params);
  SetPendingPartitionContainer("");
#if defined(USE_AURA)
  if (web_contents_) {
    ui::PlatformWindowInitProperties props;
    props.bounds = gfx::Rect(width_, height_);
    host_ = aura::WindowTreeHost::Create(std::move(props));
    host_->InitHost();
    host_->SetBoundsInPixels(gfx::Rect(width_, height_));
    host_->window()->Show();
    host_->Show();
    if (aura::Window *content_win = web_contents_->GetNativeView()) {
      host_->window()->AddChild(content_win);
      content_win->SetBounds(gfx::Rect(width_, height_));
      content_win->Show();
    }
  }
#endif
  if (web_contents_) {
    if (auto *rwhv = web_contents_->GetRenderWidgetHostView()) {
      rwhv->SetSize(gfx::Size(width_, height_));
    }
    web_contents_->WasShown();
  }
  Observe(web_contents_.get());
  state_.width = width_;
  state_.height = height_;
  LoadUrl(url);
}

PbContentTab::~PbContentTab() {
  Observe(nullptr);
  web_contents_.reset();
#if defined(USE_AURA)
  host_.reset();
#endif
}

content::RenderWidgetHost *PbContentTab::GetRenderWidgetHost() const {
  if (!web_contents_)
    return nullptr;
  auto *rwhv = web_contents_->GetRenderWidgetHostView();
  return rwhv ? rwhv->GetRenderWidgetHost() : nullptr;
}

void PbContentTab::Resize(int width, int height) {
  width = std::max(1, width);
  height = std::max(1, height);
  if (width == width_ && height == height_)
    return;
  width_ = width;
  height_ = height;
#if defined(USE_AURA)
  if (host_) {
    host_->SetBoundsInPixels(gfx::Rect(width_, height_));
  }
  if (web_contents_) {
    if (aura::Window *content_win = web_contents_->GetNativeView()) {
      content_win->SetBounds(gfx::Rect(width_, height_));
    }
  }
#endif
  if (web_contents_) {
    if (auto *rwhv = web_contents_->GetRenderWidgetHostView()) {
      rwhv->SetSize(gfx::Size(width_, height_));
    }
  }
  RequestFrameReadback();
}

void PbContentTab::SetBackground(bool hidden, bool freeze) {
  if (!web_contents_)
    return;
  if (hidden) {
    if (!bg_hidden_) {
      web_contents_->WasHidden();
      bg_hidden_ = true;
    }
    if (freeze && !bg_frozen_) {
      web_contents_->SetPageFrozen(true);
      bg_frozen_ = true;
    } else if (!freeze && bg_frozen_) {
      web_contents_->SetPageFrozen(false);
      bg_frozen_ = false;
    }
  } else {
    if (bg_frozen_) {
      web_contents_->SetPageFrozen(false);
      bg_frozen_ = false;
    }
    if (bg_hidden_) {
      web_contents_->WasShown();
      bg_hidden_ = false;
      RequestFrameReadback();
    }
  }
}

void PbContentTab::LoadUrl(const std::string &url) {
  if (!web_contents_ || url.empty())
    return;
  std::string target = url;
  const pb_engine_policy pol = SnapshotPolicy();
  char cleaned[2048];
  const int stripped = pb_net_clean_url(url.c_str(), cleaned, sizeof(cleaned), &pol);
  if (stripped > 0) {
    target = cleaned;
  }
  content::NavigationController::LoadURLParams params{GURL(target)};
  params.transition_type = ui::PAGE_TRANSITION_TYPED;
  web_contents_->GetController().LoadURLWithParams(params);
  {
    std::lock_guard<std::mutex> lock(mu_);
    CopyStr(state_.url, sizeof(state_.url), target);
    state_.stripped_tracking_params += stripped;
    state_.loading = 1;
  }
}

void PbContentTab::GoBack() {
  if (web_contents_ && web_contents_->GetController().CanGoBack())
    web_contents_->GetController().GoBack();
}

void PbContentTab::GoForward() {
  if (web_contents_ && web_contents_->GetController().CanGoForward())
    web_contents_->GetController().GoForward();
}

void PbContentTab::Reload() {
  if (web_contents_)
    web_contents_->GetController().Reload(content::ReloadType::NORMAL, false);
}

void PbContentTab::Stop() {
  if (web_contents_)
    web_contents_->Stop();
}

void PbContentTab::SetZoom(int zoom_percent) {
  if (!web_contents_)
    return;
  const int clamped = std::clamp(zoom_percent, 25, 500);
  const double level =
      blink::ZoomFactorToZoomLevel(static_cast<double>(clamped) / 100.0);
  content::HostZoomMap::SetZoomLevel(web_contents_.get(), level);
}

void PbContentTab::Find(const char *query, int forward, int match_case,
                        int find_next) {
  if (!web_contents_ || !query || query[0] == '\0')
    return;
  auto opts = blink::mojom::FindOptions::New();
  opts->forward = (forward != 0);
  opts->match_case = (match_case != 0);
  opts->new_session = (find_next == 0);
  opts->find_match = true;
  web_contents_->Find(base::UTF8ToUTF16(query), std::move(opts), false,
                      [](int) {});
}

void PbContentTab::StopFind() {
  if (web_contents_)
    web_contents_->StopFinding(content::STOP_FIND_ACTION_CLEAR_SELECTION);
}

void PbContentTab::MouseMove(int x, int y, int leave) {
  auto *rwh = GetRenderWidgetHost();
  if (!rwh)
    return;
  const auto type = leave ? blink::WebInputEvent::Type::kMouseLeave
                          : blink::WebInputEvent::Type::kMouseMove;
  const gfx::PointF pt(static_cast<float>(x), static_cast<float>(y));
  blink::WebMouseEvent ev(type, pt, pt,
                          blink::WebPointerProperties::Button::kNoButton, 0,
                          mouse_mods_, base::TimeTicks::Now());
  rwh->ForwardMouseEvent(ev);
}

void PbContentTab::MouseButton(int x, int y, int button, int mouse_up,
                               int click_count) {
  auto *rwh = GetRenderWidgetHost();
  if (!rwh)
    return;
  auto btn = blink::WebPointerProperties::Button::kLeft;
  int mod_bit = blink::WebInputEvent::kLeftButtonDown;
  if (button == 2) {
    btn = blink::WebPointerProperties::Button::kMiddle;
    mod_bit = blink::WebInputEvent::kMiddleButtonDown;
  } else if (button == 3) {
    btn = blink::WebPointerProperties::Button::kRight;
    mod_bit = blink::WebInputEvent::kRightButtonDown;
  }
  if (mouse_up)
    mouse_mods_ &= ~mod_bit;
  else
    mouse_mods_ |= mod_bit;
  if (!mouse_up)
    rwh->Focus();
  const auto type = mouse_up ? blink::WebInputEvent::Type::kMouseUp
                             : blink::WebInputEvent::Type::kMouseDown;
  const gfx::PointF pt(static_cast<float>(x), static_cast<float>(y));
  blink::WebMouseEvent ev(type, pt, pt, btn, std::max(1, click_count),
                          mouse_mods_, base::TimeTicks::Now());
  rwh->ForwardMouseEvent(ev);
}

void PbContentTab::MouseWheel(int x, int y, int dx, int dy) {
  auto *rwh = GetRenderWidgetHost();
  if (!rwh)
    return;
  blink::WebMouseWheelEvent ev(blink::WebInputEvent::Type::kMouseWheel,
                               mouse_mods_, base::TimeTicks::Now());
  ev.SetPositionInWidget(static_cast<float>(x), static_cast<float>(y));
  ev.SetPositionInScreen(static_cast<float>(x), static_cast<float>(y));
  ev.delta_x = static_cast<float>(dx);
  ev.delta_y = static_cast<float>(dy);
  ev.wheel_ticks_x = ev.delta_x / 120.0f;
  ev.wheel_ticks_y = ev.delta_y / 120.0f;
  ev.phase = blink::WebMouseWheelEvent::kPhaseBegan;
  ev.has_synthetic_phase = true;
  rwh->ForwardWheelEvent(ev);
}

void PbContentTab::Key(int windows_vk, uint32_t mods, int is_down) {
  auto *rwh = GetRenderWidgetHost();
  if (!rwh)
    return;
  const int bmods = ToBlinkModifiers(mods);
  const auto type = is_down ? blink::WebInputEvent::Type::kRawKeyDown
                            : blink::WebInputEvent::Type::kKeyUp;
  input::NativeWebKeyboardEvent ev(type, bmods, base::TimeTicks::Now());
  ev.windows_key_code = windows_vk;
  ev.native_key_code = windows_vk;
  rwh->ForwardKeyboardEvent(ev);

  if (is_down && windows_vk == 0x0D &&
      (bmods & (blink::WebInputEvent::kControlKey |
                blink::WebInputEvent::kAltKey |
                blink::WebInputEvent::kMetaKey)) == 0) {
    input::NativeWebKeyboardEvent ch(blink::WebInputEvent::Type::kChar, bmods,
                                     base::TimeTicks::Now());
    ch.windows_key_code = 0x0D;
    ch.native_key_code = 0x0D;
    ch.text[0] = u'\r';
    ch.unmodified_text[0] = u'\r';
    rwh->ForwardKeyboardEvent(ch);
  }
}

void PbContentTab::Char(uint32_t codepoint) {
  auto *rwh = GetRenderWidgetHost();
  if (!rwh || codepoint == 0 || codepoint > 0xFFFFu)
    return;
  input::NativeWebKeyboardEvent ev(blink::WebInputEvent::Type::kChar, 0,
                                   base::TimeTicks::Now());
  ev.windows_key_code = static_cast<int>(codepoint);
  ev.text[0] = static_cast<char16_t>(codepoint);
  ev.unmodified_text[0] = static_cast<char16_t>(codepoint);
  rwh->ForwardKeyboardEvent(ev);
}

void PbContentTab::RequestFrameReadback() {
  if (!web_contents_ || bg_hidden_ || capture_in_flight_.exchange(true))
    return;
  auto *rwhv = web_contents_->GetRenderWidgetHostView();
  if (!rwhv || !rwhv->IsSurfaceAvailableForCopy()) {
    capture_in_flight_.store(false);
    return;
  }
  rwhv->CopyFromSurface(
      gfx::Rect(), gfx::Size(width_, height_), base::TimeDelta(),
      base::BindOnce(
          [](PbContentTab *self, const content::CopyFromSurfaceResult &res) {
            if (res.has_value()) {
              self->OnFrameCaptured(res->bitmap);
            } else {
              self->OnFrameCaptureFailed();
            }
          },
          base::Unretained(this)));
}

void PbContentTab::OnFrameCaptureFailed() {
  capture_in_flight_.store(false);
}

void PbContentTab::OnFrameCaptured(const SkBitmap &bitmap) {
  capture_in_flight_.store(false);
  if (bitmap.drawsNothing() || bitmap.width() <= 0 || bitmap.height() <= 0)
    return;
  const int w = bitmap.width();
  const int h = bitmap.height();
  const size_t need = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
  std::lock_guard<std::mutex> lock(mu_);
  rgba_.resize(need);
  const SkImageInfo dst_info = SkImageInfo::Make(
      w, h, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
  if (bitmap.readPixels(dst_info, rgba_.data(), static_cast<size_t>(w) * 4u, 0, 0)) {
    state_.width = w;
    state_.height = h;
    state_.frame_rev++;
    if (state_.frame_rev == 1) {
      std::fprintf(stderr, "[pb-content] first frame captured: %dx%d\n", w, h);
    }
  }
}

bool PbContentTab::PollState(pb_engine_tab_state *out) {
  if (!out)
    return false;
  if (web_contents_) {
    auto &ctrl = web_contents_->GetController();
    const auto &c = GetPrivacyCounters();
    std::lock_guard<std::mutex> lock(mu_);
    state_.can_go_back = ctrl.CanGoBack() ? 1 : 0;
    state_.can_go_forward = ctrl.CanGoForward() ? 1 : 0;
    state_.blocked_trackers =
        c.blocked_trackers.load(std::memory_order_relaxed);
    state_.blocked_images = c.blocked_images.load(std::memory_order_relaxed);
    state_.https_upgrades = c.https_upgrades.load(std::memory_order_relaxed);
    state_.blocked_local_requests =
        c.blocked_local_requests.load(std::memory_order_relaxed);
    state_.stripped_tracking_params =
        c.stripped_tracking_params.load(std::memory_order_relaxed);
    state_.librejs_free_scripts =
        c.librejs_free_scripts.load(std::memory_order_relaxed);
    state_.librejs_blocked_scripts =
        c.librejs_blocked_scripts.load(std::memory_order_relaxed);
    *out = state_;
  } else {
    std::lock_guard<std::mutex> lock(mu_);
    *out = state_;
  }
  RequestFrameReadback();
  return true;
}

bool PbContentTab::CopyRgba(uint8_t *dst, size_t cap, int *out_w, int *out_h,
                            uint64_t *out_rev) {
  std::lock_guard<std::mutex> lock(mu_);
  if (rgba_.empty() || cap < rgba_.size())
    return false;
  std::memcpy(dst, rgba_.data(), rgba_.size());
  if (out_w) *out_w = state_.width;
  if (out_h) *out_h = state_.height;
  if (out_rev) *out_rev = state_.frame_rev;
  return true;
}

void PbContentTab::DidStartLoading() {
  std::lock_guard<std::mutex> lock(mu_);
  state_.loading = 1;
}

void PbContentTab::DidStopLoading() {
  std::string cur_url;
  {
    std::lock_guard<std::mutex> lock(mu_);
    state_.loading = 0;
    cur_url = state_.url;
  }
  if (web_contents_ && !cur_url.empty()) {
    if (auto *rfh = web_contents_->GetPrimaryMainFrame()) {
      const pb_engine_policy pol = SnapshotPolicy();
      if (cur_url.rfind("http://", 0) == 0 ||
          cur_url.rfind("https://", 0) == 0) {
        char pjs[8192];
        if (pb_build_privacy_inject_js(&pol, pjs, sizeof(pjs)) > 0) {
          rfh->ExecuteJavaScriptForTests(base::UTF8ToUTF16(pjs),
                                         base::NullCallback(),
                                         content::ISOLATED_WORLD_ID_GLOBAL);
        }
        if (pol.reader_mode > 0 &&
            pb_build_reader_mode_js(pol.reader_mode == 1 ? 1 : 0, pjs,
                                    sizeof(pjs)) > 0) {
          rfh->ExecuteJavaScriptForTests(base::UTF8ToUTF16(pjs),
                                         base::NullCallback(),
                                         content::ISOLATED_WORLD_ID_GLOBAL);
        }
      }
      std::string cs_js = ExtBuildContentScripts(cur_url.c_str());
      if (!cs_js.empty()) {
        rfh->ExecuteJavaScriptForTests(base::UTF8ToUTF16(cs_js),
                                       base::NullCallback(),
                                       content::ISOLATED_WORLD_ID_GLOBAL);
      }
    }
  }
  RequestFrameReadback();
}

void PbContentTab::TitleWasSet(content::NavigationEntry *entry) {
  if (!entry)
    return;
  std::lock_guard<std::mutex> lock(mu_);
  CopyStr(state_.title, sizeof(state_.title),
          base::UTF16ToUTF8(entry->GetTitleForDisplay()));
}

void PbContentTab::DidFinishNavigation(content::NavigationHandle *handle) {
  if (!handle || !handle->IsInPrimaryMainFrame() || !handle->HasCommitted())
    return;
  std::string tls_ver, tls_cip, tls_sub, tls_iss, tls_fp;
  if (web_contents_) {
    if (auto *entry = web_contents_->GetController().GetLastCommittedEntry()) {
      const auto &ssl = entry->GetSSL();
      if (ssl.certificate) {
        switch (net::SSLConnectionStatusToVersion(ssl.connection_status)) {
        case net::SSL_CONNECTION_VERSION_TLS1_3: tls_ver = "TLSv1.3"; break;
        case net::SSL_CONNECTION_VERSION_TLS1_2: tls_ver = "TLSv1.2"; break;
        case net::SSL_CONNECTION_VERSION_QUIC: tls_ver = "QUIC/TLSv1.3"; break;
        default: tls_ver = "TLS"; break;
        }
        const uint16_t cs =
            net::SSLConnectionStatusToCipherSuite(ssl.connection_status);
        char cbuf[64];
        std::snprintf(cbuf, sizeof(cbuf), "BoringSSL 0x%04X",
                      static_cast<unsigned>(cs));
        tls_cip = cbuf;
        tls_sub = ssl.certificate->subject().GetDisplayName();
        tls_iss = ssl.certificate->issuer().GetDisplayName();
        if (ssl.certificate->cert_buffer()) {
          char fp_buf[96] = "";
          pb_sha256_colon_hex(
              CRYPTO_BUFFER_data(ssl.certificate->cert_buffer()),
              CRYPTO_BUFFER_len(ssl.certificate->cert_buffer()), fp_buf,
              sizeof(fp_buf));
          tls_fp = fp_buf;
          if (!tls_fp.empty() &&
              pb_tls_tofu_check(handle->GetURL().host().c_str(),
                                tls_fp.c_str())) {
            RecordAuditEvent("tofu-mismatch", handle->GetURL().host().c_str());
            tls_cip += " [TOFU CERT CHANGED!]";
          }
        }
      }
    }
  }
  std::lock_guard<std::mutex> lock(mu_);
  CopyStr(state_.url, sizeof(state_.url), handle->GetURL().spec());
  if (!tls_ver.empty()) {
    CopyStr(state_.tls_version, sizeof(state_.tls_version), tls_ver);
    CopyStr(state_.tls_cipher, sizeof(state_.tls_cipher), tls_cip);
    CopyStr(state_.tls_subject, sizeof(state_.tls_subject), tls_sub);
    CopyStr(state_.tls_issuer, sizeof(state_.tls_issuer), tls_iss);
    CopyStr(state_.tls_fingerprint, sizeof(state_.tls_fingerprint), tls_fp);
  }
}

} // namespace pb_content

// ---- Exported Pure-C11 Engine ABI (pb_engine_capi.h) -----------------------

struct pb_engine_tab {
  std::unique_ptr<pb_content::PbContentTab> impl;
};

extern "C" {

PB_CONTENT_EXPORT int pb_engine_preinit(int argc, char **argv) {
#if defined(__ANDROID__)
  (void)argc;
  (void)argv;
  return -1;
#else
  if (!base::CommandLine::InitializedForCurrentProcess()) {
    base::CommandLine::Init(argc, argv);
  }
  const auto *cmd = base::CommandLine::ForCurrentProcess();
  if (!cmd->HasSwitch("type"))
    return -1;
  pb_content::PbContentMainDelegate delegate;
  content::ContentMainParams params(&delegate);
  params.argc = argc;
  params.argv = const_cast<const char **>(argv);
  return content::ContentMain(std::move(params));
#endif
}

PB_CONTENT_EXPORT int pb_engine_init(int argc, char **argv,
                                     int software_rendering,
                                     const char *profile_dir) {
  if (pb_content::g_initialized)
    return 1;
#if defined(__ANDROID__)
  pb_content::InstallAndroidEngineAssets();
#endif
  if (!base::CommandLine::InitializedForCurrentProcess()) {
    base::CommandLine::Init(argc, argv);
  }
  if (software_rendering) {
    auto *cmd = base::CommandLine::ForCurrentProcess();
    cmd->AppendSwitch("disable-gpu");
    cmd->AppendSwitch("disable-gpu-compositing");
  }
  pb_content::g_delegate = new pb_content::PbContentMainDelegate();
  pb_content::g_runner = content::ContentMainRunner::Create().release();
  content::ContentMainParams params(pb_content::g_delegate);
#if !defined(__ANDROID__)
  params.argc = argc;
  params.argv = const_cast<const char **>(argv);
#endif
  if (pb_content::g_runner->Initialize(std::move(params)) != -1) {
    delete pb_content::g_runner;
    pb_content::g_runner = nullptr;
    delete pb_content::g_delegate;
    pb_content::g_delegate = nullptr;
    return 0;
  }
  // Drives ContentMainRunnerImpl::RunBrowser() -> PbContentMainDelegate::RunProcess()
  // which initializes BrowserMainRunner (UI/IO threads, NetworkService, Viz)
  // and returns 0 so skiff/SDL3 retains control of the outer event loop.
  if (pb_content::g_runner->Run() != 0) {
    pb_content::g_delegate->ShutdownBrowserRunner();
    pb_content::g_runner->Shutdown();
    delete pb_content::g_runner;
    pb_content::g_runner = nullptr;
    delete pb_content::g_delegate;
    pb_content::g_delegate = nullptr;
    return 0;
  }
#if defined(USE_AURA)
  if (!display::Screen::HasScreen()) {
    pb_content::g_screen = new aura::ScreenOzone();
  }
#endif
  base::FilePath ppath;
  if (profile_dir && profile_dir[0] != '\0') {
    ppath = base::FilePath(profile_dir).AppendASCII("content");
    pb_content::g_persistent = true;
  } else {
    pb_content::g_persistent = false;
  }
  pb_content::g_context = new pb_content::PbBrowserContext(ppath);
  pb_content::ExtInit(profile_dir);
  if (profile_dir && profile_dir[0] != '\0') {
    char fdir[PATH_MAX];
    std::snprintf(fdir, sizeof(fdir), "%s/filters", profile_dir);
    pb_fl_global_load_dir(fdir);
  }
  pb_content::g_initialized = true;
  return 1;
}

PB_CONTENT_EXPORT int pb_engine_is_persistent(void) {
  return pb_content::g_persistent ? 1 : 0;
}

PB_CONTENT_EXPORT void pb_engine_shutdown(void) {
  if (!pb_content::g_initialized)
    return;
  delete pb_content::g_context;
  pb_content::g_context = nullptr;
#if defined(USE_AURA)
  delete pb_content::g_screen;
  pb_content::g_screen = nullptr;
#endif
  if (pb_content::g_delegate) {
    pb_content::g_delegate->ShutdownBrowserRunner();
  }
  if (pb_content::g_runner) {
    pb_content::g_runner->Shutdown();
    delete pb_content::g_runner;
    pb_content::g_runner = nullptr;
  }
  delete pb_content::g_delegate;
  pb_content::g_delegate = nullptr;
  pb_content::g_initialized = false;
}

PB_CONTENT_EXPORT void pb_engine_pump(void) {
  if (!pb_content::g_initialized)
    return;
  base::RunLoop().RunUntilIdle();
}

PB_CONTENT_EXPORT int pb_engine_is_live(void) {
  return pb_content::g_initialized ? 1 : 0;
}

PB_CONTENT_EXPORT const char *pb_engine_backend_name(void) {
  return "Chromium //content (" PB_CONTENT_PROFILE_NAME ")";
}

PB_CONTENT_EXPORT void pb_engine_get_caps(pb_engine_caps *out_caps) {
  if (!out_caps)
    return;
  std::memset(out_caps, 0, sizeof(*out_caps));
  out_caps->flags = PB_CAP_LIVE_WEB | PB_CAP_JS_ENGINE | PB_CAP_TLS |
                    PB_CAP_IMAGE_FILTER | PB_CAP_CONTAINERS |
                    PB_CAP_EXTENSIONS;
#if PB_CONTENT_JITLESS
  out_caps->flags |= PB_CAP_JITLESS;
#endif
#if defined(__ANDROID__)
  out_caps->flags |= PB_CAP_ANDROID_TARGET;
#endif
  std::snprintf(out_caps->engine_id, sizeof(out_caps->engine_id),
                "pb-content-%s", PB_CONTENT_PROFILE_NAME);
#if PB_CONTENT_JITLESS
  std::snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
                "V8 (jitless, hardened, no-WASM)");
#elif PB_CONTENT_TRIMMED
  std::snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
                "V8 (trimmed //content)");
#else
  std::snprintf(out_caps->js_engine, sizeof(out_caps->js_engine),
                "V8 (full //content)");
#endif
  std::snprintf(out_caps->tls_backend, sizeof(out_caps->tls_backend),
                "BoringSSL (Chromium //net)");
}

PB_CONTENT_EXPORT int pb_engine_poll_downloads(pb_engine_download_info *out,
                                               int max_count) {
  (void)out;
  (void)max_count;
  return 0;
}

PB_CONTENT_EXPORT void pb_engine_apply_policy(const pb_engine_policy *policy) {
  if (policy)
    pb_content::StorePolicy(*policy);
}

PB_CONTENT_EXPORT void pb_engine_clear_cookies(const char *container_key) {
  (void)container_key;
  if (!pb_content::g_initialized || !pb_content::g_context)
    return;
  if (auto *remover = pb_content::g_context->GetBrowsingDataRemover()) {
    // Also purge HTTP/CORS/prefetch/prerender caches & Privacy Sandbox state
    // alongside cookies (Chromium 158 clears HttpAuthCache with DATA_TYPE_COOKIES, #24, #61).
    remover->Remove(
        base::Time(), base::Time::Max(),
        content::BrowsingDataRemover::DATA_TYPE_COOKIES |
            content::BrowsingDataRemover::DATA_TYPE_CACHE |
            content::BrowsingDataRemover::DATA_TYPE_PREFETCH_CACHE |
            content::BrowsingDataRemover::DATA_TYPE_PRERENDER_CACHE |
            content::BrowsingDataRemover::DATA_TYPE_PRIVACY_SANDBOX,
        content::BrowsingDataRemover::ORIGIN_TYPE_UNPROTECTED_WEB |
            content::BrowsingDataRemover::ORIGIN_TYPE_PROTECTED_WEB);
  }
}

PB_CONTENT_EXPORT void pb_engine_clear_cache(void) {
  if (!pb_content::g_initialized || !pb_content::g_context)
    return;
  if (auto *remover = pb_content::g_context->GetBrowsingDataRemover()) {
    remover->Remove(
        base::Time(), base::Time::Max(),
        content::BrowsingDataRemover::DATA_TYPE_CACHE |
            content::BrowsingDataRemover::DATA_TYPE_PREFETCH_CACHE |
            content::BrowsingDataRemover::DATA_TYPE_PRERENDER_CACHE,
        content::BrowsingDataRemover::ORIGIN_TYPE_UNPROTECTED_WEB |
            content::BrowsingDataRemover::ORIGIN_TYPE_PROTECTED_WEB);
  }
}

PB_CONTENT_EXPORT void pb_engine_rotate_fingerprint_seed(void) {
  pb_engine_policy pol = pb_content::SnapshotPolicy();
  static std::atomic<uint64_t> seq{1};
  uint64_t s = static_cast<uint64_t>(std::time(nullptr)) ^
               (seq.fetch_add(1, std::memory_order_relaxed) *
                0x9E3779B97F4A7C15ULL);
  if (s == 0)
    s = 1;
  pol.fingerprint_seed = s;
  pb_content::StorePolicy(pol);
  pb_content::ResetPrivacyCounters();
  pb_tls_tofu_clear();
}

PB_CONTENT_EXPORT int pb_engine_reload_filters(const char *filters_dir) {
  return pb_content::ReloadFilterLists(filters_dir);
}

PB_CONTENT_EXPORT int pb_engine_filter_rule_count(void) {
  return pb_content::FilterRuleCount();
}

PB_CONTENT_EXPORT int pb_engine_get_audit_log(
    pb_engine_audit_entry *out_entries, int max_count) {
  return pb_content::CopyRecentAuditEvents(out_entries, max_count);
}

PB_CONTENT_EXPORT void pb_engine_clear_audit_log(void) {
  pb_content::ClearAuditEvents();
}

PB_CONTENT_EXPORT pb_engine_tab *pb_engine_tab_create(
    const char *url, int width, int height, const char *container_key) {
  if (!pb_content::g_initialized || !pb_content::g_context)
    return nullptr;
  auto *tab = new pb_engine_tab();
  tab->impl = std::make_unique<pb_content::PbContentTab>(
      pb_content::g_context, url ? url : "about:blank", width, height,
      container_key ? container_key : "");
  return tab;
}

PB_CONTENT_EXPORT void pb_engine_tab_destroy(pb_engine_tab *tab) { delete tab; }

PB_CONTENT_EXPORT void pb_engine_tab_resize(pb_engine_tab *tab, int w, int h) {
  if (tab && tab->impl) tab->impl->Resize(w, h);
}

PB_CONTENT_EXPORT void pb_engine_tab_set_background(pb_engine_tab *tab,
                                                    int hidden, int freeze) {
  if (tab && tab->impl) tab->impl->SetBackground(hidden != 0, freeze != 0);
}

PB_CONTENT_EXPORT void pb_engine_tab_load_url(pb_engine_tab *tab, const char *url) {
  if (tab && tab->impl && url) tab->impl->LoadUrl(url);
}

PB_CONTENT_EXPORT void pb_engine_tab_go_back(pb_engine_tab *tab) {
  if (tab && tab->impl) tab->impl->GoBack();
}

PB_CONTENT_EXPORT void pb_engine_tab_go_forward(pb_engine_tab *tab) {
  if (tab && tab->impl) tab->impl->GoForward();
}

PB_CONTENT_EXPORT void pb_engine_tab_reload(pb_engine_tab *tab) {
  if (tab && tab->impl) tab->impl->Reload();
}

PB_CONTENT_EXPORT void pb_engine_tab_stop_load(pb_engine_tab *tab) {
  if (tab && tab->impl) tab->impl->Stop();
}

PB_CONTENT_EXPORT void pb_engine_tab_copy(pb_engine_tab *tab) {
  if (tab && tab->impl && tab->impl->web_contents())
    tab->impl->web_contents()->Copy();
}

PB_CONTENT_EXPORT void pb_engine_tab_paste(pb_engine_tab *tab) {
  if (tab && tab->impl && tab->impl->web_contents())
    tab->impl->web_contents()->Paste();
}

PB_CONTENT_EXPORT void pb_engine_tab_select_all(pb_engine_tab *tab) {
  if (tab && tab->impl && tab->impl->web_contents())
    tab->impl->web_contents()->SelectAll();
}

PB_CONTENT_EXPORT void pb_engine_tab_set_zoom(pb_engine_tab *tab, int pct) {
  if (tab && tab->impl) tab->impl->SetZoom(pct);
}

PB_CONTENT_EXPORT void pb_engine_tab_find(pb_engine_tab *tab, const char *q,
                                          int fwd, int mc, int next) {
  if (tab && tab->impl) tab->impl->Find(q, fwd, mc, next);
}

PB_CONTENT_EXPORT void pb_engine_tab_stop_find(pb_engine_tab *tab) {
  if (tab && tab->impl) tab->impl->StopFind();
}

PB_CONTENT_EXPORT void pb_engine_tab_mouse_move(pb_engine_tab *t, int x, int y, int l) {
  if (t && t->impl) t->impl->MouseMove(x, y, l);
}

PB_CONTENT_EXPORT void pb_engine_tab_mouse_button(pb_engine_tab *t, int x, int y, int b, int up, int c) {
  if (t && t->impl) t->impl->MouseButton(x, y, b, up, c);
}

PB_CONTENT_EXPORT void pb_engine_tab_mouse_wheel(pb_engine_tab *t, int x, int y, int dx, int dy) {
  if (t && t->impl) t->impl->MouseWheel(x, y, dx, dy);
}

PB_CONTENT_EXPORT void pb_engine_tab_key(pb_engine_tab *t, int vk, uint32_t m, int d) {
  if (t && t->impl) t->impl->Key(vk, m, d);
}

PB_CONTENT_EXPORT void pb_engine_tab_char(pb_engine_tab *t, uint32_t cp) {
  if (t && t->impl) t->impl->Char(cp);
}

PB_CONTENT_EXPORT int pb_engine_tab_poll(pb_engine_tab *tab,
                                         pb_engine_tab_state *out_state) {
  return (tab && tab->impl && tab->impl->PollState(out_state)) ? 1 : 0;
}

PB_CONTENT_EXPORT int pb_engine_tab_copy_rgba(pb_engine_tab *tab,
                                              uint8_t *dst_rgba, size_t dst_cap,
                                              int *out_w, int *out_h,
                                              uint64_t *out_rev) {
  return (tab && tab->impl &&
          tab->impl->CopyRgba(dst_rgba, dst_cap, out_w, out_h, out_rev))
             ? 1
             : 0;
}

PB_CONTENT_EXPORT int pb_engine_tab_copy_favicon_rgba(pb_engine_tab *t, uint8_t *d,
                                                      size_t c, int *w, int *h,
                                                      uint64_t *r) {
  (void)t; (void)d; (void)c; (void)w; (void)h; (void)r;
  return 0;
}

PB_CONTENT_EXPORT void pb_engine_tab_set_app_id(pb_engine_tab *tab,
                                                uint64_t app_tab_id) {
  if (tab && tab->impl) tab->impl->SetAppId(app_tab_id);
}

// Native Stage 2 PB-GeckoExt hooks over direct //content/ (AGPL-3.0-only).
PB_CONTENT_EXPORT int pb_engine_ext_install(const char *p, char *u, size_t uc, char *e, size_t ec) {
  return pb_content::ExtInstall(p, u, uc, e, ec);
}
PB_CONTENT_EXPORT int pb_engine_ext_remove(const char *u) {
  return pb_content::ExtRemove(u);
}
PB_CONTENT_EXPORT int pb_engine_ext_set_enabled(const char *u, int en) {
  return pb_content::ExtSetEnabled(u, en);
}
PB_CONTENT_EXPORT int pb_engine_ext_list(pb_engine_ext_info *o, int m) {
  return pb_content::ExtList(o, m);
}
PB_CONTENT_EXPORT void pb_engine_ext_sync_tabs(const char *j) { (void)j; }
PB_CONTENT_EXPORT void pb_engine_ext_sync_bookmarks(const char *j) { (void)j; }
PB_CONTENT_EXPORT void pb_engine_ext_sync_history(const char *j) { (void)j; }
PB_CONTENT_EXPORT int pb_engine_ext_poll_action(char *o, size_t c) { if (o && c) o[0] = '\0'; return 0; }
PB_CONTENT_EXPORT int pb_engine_ext_list_menus(pb_engine_ext_menu_item *o, int m) { (void)o; (void)m; return 0; }
PB_CONTENT_EXPORT void pb_engine_ext_click_menu(const char *u, const char *m, uint64_t t, const char *p, const char *l, const char *s) {
  (void)u; (void)m; (void)t; (void)p; (void)l; (void)s;
}
PB_CONTENT_EXPORT int pb_engine_ext_copy_icon_rgba(const char *u, uint8_t *d, size_t c, int *w, int *h, uint64_t *r) {
  (void)u; (void)d; (void)c; (void)w; (void)h; (void)r; return 0;
}
PB_CONTENT_EXPORT void pb_engine_ext_trigger_action(const char *u, uint64_t t) { (void)u; (void)t; }
PB_CONTENT_EXPORT int pb_engine_ext_popup_open(const char *u, int w, int h) { (void)u; (void)w; (void)h; return 0; }
PB_CONTENT_EXPORT void pb_engine_ext_popup_close(void) {}
PB_CONTENT_EXPORT int pb_engine_ext_popup_poll(int *w, int *h, uint64_t *r) { (void)w; (void)h; (void)r; return 0; }
PB_CONTENT_EXPORT int pb_engine_ext_popup_copy_rgba(uint8_t *d, size_t c, int *w, int *h, uint64_t *r) {
  (void)d; (void)c; (void)w; (void)h; (void)r; return 0;
}
PB_CONTENT_EXPORT void pb_engine_ext_popup_mouse_move(int x, int y, int l) { (void)x; (void)y; (void)l; }
PB_CONTENT_EXPORT void pb_engine_ext_popup_mouse_button(int x, int y, int b, int u, int c) {
  (void)x; (void)y; (void)b; (void)u; (void)c;
}
PB_CONTENT_EXPORT void pb_engine_ext_popup_mouse_wheel(int x, int y, int dx, int dy) {
  (void)x; (void)y; (void)dx; (void)dy;
}
PB_CONTENT_EXPORT void pb_engine_ext_popup_key(int vk, uint32_t m, int d) { (void)vk; (void)m; (void)d; }
PB_CONTENT_EXPORT void pb_engine_ext_popup_char(uint32_t cp) { (void)cp; }

#if defined(__ANDROID__)
// Pure-FOSS Android isolatedProcess=true ChildProcessService native entrypoint
// (Critique #21): installs inherited IPC FDs and launches Chromium's child
// process main loop inside the isolated Android sandbox service PID.
PB_CONTENT_EXPORT jint
Java_org_progressivesoftware_browser_PbChildProcessService_nativeRunChildProcess(
    JNIEnv *env, jclass /*clazz*/, jobjectArray jargv, jintArray jkeys,
    jintArray jfds) {
  std::vector<std::string> arg_storage;
  std::vector<const char *> argv_ptrs;
  if (jargv) {
    const jsize n = env->GetArrayLength(jargv);
    arg_storage.reserve(static_cast<size_t>(n) + 1u);
    for (jsize i = 0; i < n; ++i) {
      auto *js = static_cast<jstring>(env->GetObjectArrayElement(jargv, i));
      if (!js) continue;
      const char *utf = env->GetStringUTFChars(js, nullptr);
      arg_storage.emplace_back(utf ? utf : "");
      if (utf) env->ReleaseStringUTFChars(js, utf);
      env->DeleteLocalRef(js);
    }
  }
  if (arg_storage.empty()) {
    arg_storage.emplace_back("pb-child");
  }
  argv_ptrs.reserve(arg_storage.size());
  for (const auto &s : arg_storage)
    argv_ptrs.push_back(s.c_str());

  if (!base::CommandLine::InitializedForCurrentProcess()) {
    base::CommandLine::Init(static_cast<int>(argv_ptrs.size()),
                            argv_ptrs.data());
  }

  if (jkeys && jfds) {
    const jsize nk = env->GetArrayLength(jkeys);
    const jsize nf = env->GetArrayLength(jfds);
    const jsize n = std::min(nk, nf);
    if (n > 0) {
      jint *keys = env->GetIntArrayElements(jkeys, nullptr);
      jint *fds = env->GetIntArrayElements(jfds, nullptr);
      auto *gd = base::GlobalDescriptors::GetInstance();
      for (jsize i = 0; i < n; ++i) {
        if (fds[i] >= 0) {
          gd->Set(static_cast<base::GlobalDescriptors::Key>(keys[i]), fds[i]);
        }
      }
      env->ReleaseIntArrayElements(jkeys, keys, JNI_ABORT);
      env->ReleaseIntArrayElements(jfds, fds, JNI_ABORT);
    }
  }

  pb_content::PbContentMainDelegate delegate;
  auto runner = content::ContentMainRunner::Create();
  content::ContentMainParams params(&delegate);
  return static_cast<jint>(
      content::RunContentProcess(std::move(params), runner.get()));
}
#endif

} // extern "C"
