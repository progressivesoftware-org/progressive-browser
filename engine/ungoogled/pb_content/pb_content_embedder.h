// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_embedder.h: internal C++ declarations for Progressive Browser's
// direct Chromium //content/ embedder (Desktop Linux & Android).
#ifndef PB_CONTENT_EMBEDDER_H_
#define PB_CONTENT_EMBEDDER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "base/files/file_path.h"
#include "content/public/app/content_main_delegate.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/browser_main_runner.h"
#include "content/public/browser/content_browser_client.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/content_client.h"

#if defined(USE_AURA)
namespace aura {
class WindowTreeHost;
}
#endif

#include "pb_engine_capi.h"

#if defined(__GNUC__) || defined(__clang__)
#define PB_CONTENT_EXPORT __attribute__((visibility("default")))
#else
#define PB_CONTENT_EXPORT
#endif

namespace pb_content {

struct PbPrivacyCounters {
  std::atomic<int> blocked_trackers{0};
  std::atomic<int> blocked_images{0};
  std::atomic<int> https_upgrades{0};
  std::atomic<int> blocked_local_requests{0};
  std::atomic<int> stripped_tracking_params{0};
  std::atomic<int> librejs_free_scripts{0};
  std::atomic<int> librejs_blocked_scripts{0};
};

PbPrivacyCounters &GetPrivacyCounters();
void ResetPrivacyCounters();
int ReloadFilterLists(const char *filters_dir);
int FilterRuleCount();
void RecordAuditEvent(const char *reason, const char *url);
int CopyRecentAuditEvents(pb_engine_audit_entry *out, int max_count);
void ClearAuditEvents();

// Thread-safe global privacy & content policy mirrored from pb_engine_apply_policy().
pb_engine_policy SnapshotPolicy();
void StorePolicy(const pb_engine_policy &policy);
void SetPendingPartitionContainer(const std::string &container_key);
std::string ConsumePendingPartitionContainer();

// Minimal ContentClient backed by pb_content.pak via ui::ResourceBundle.
class PbContentClient final : public content::ContentClient {
 public:
  PbContentClient();
  ~PbContentClient() override;

  std::u16string GetLocalizedString(int message_id) override;
  std::string_view GetDataResource(
      int resource_id,
      ui::ResourceScaleFactor scale_factor) override;
  scoped_refptr<base::RefCountedMemory> GetDataResourceBytes(
      int resource_id) override;
  std::string GetDataResourceString(int resource_id) override;
  gfx::Image &GetNativeImageNamed(int resource_id) override;
};

// Standalone BrowserContext rooted at <profile_dir>/content (or off-the-record
// when profile_dir is empty). Multi-Account Containers isolate cookies, cache,
// and DOM storage through content::StoragePartitionConfig partitions.
class PbBrowserContext final : public content::BrowserContext {
 public:
  explicit PbBrowserContext(const base::FilePath &profile_path);
  ~PbBrowserContext() override;

  base::FilePath GetPath() const override;
  bool IsOffTheRecord() override;
  content::DownloadManagerDelegate *GetDownloadManagerDelegate() override;
  content::BrowserPluginGuestManager *GetGuestManager() override;
  storage::SpecialStoragePolicy *GetSpecialStoragePolicy() override;
  content::PlatformNotificationService *GetPlatformNotificationService() override;
  content::PushMessagingService *GetPushMessagingService() override;
  content::StorageNotificationService *GetStorageNotificationService() override;
  content::SSLHostStateDelegate *GetSSLHostStateDelegate() override;
  content::PermissionControllerDelegate *GetPermissionControllerDelegate() override;
  content::ReduceAcceptLanguageControllerDelegate *
  GetReduceAcceptLanguageControllerDelegate() override;
  content::ClientHintsControllerDelegate *GetClientHintsControllerDelegate() override;
  content::BackgroundFetchDelegate *GetBackgroundFetchDelegate() override;
  content::BackgroundSyncController *GetBackgroundSyncController() override;
  content::BrowsingDataRemoverDelegate *GetBrowsingDataRemoverDelegate() override;
  std::unique_ptr<content::ZoomLevelDelegate> CreateZoomLevelDelegate(
      const base::FilePath &partition_path) override;

 private:
  base::FilePath path_;
  bool off_the_record_;
};

// Direct //content/ BrowserClient enforcing ungoogled/Cromite/ETP/image-filter
// network throttles and container StoragePartition isolation.
class PbContentBrowserClient final : public content::ContentBrowserClient {
 public:
  PbContentBrowserClient();
  ~PbContentBrowserClient() override;

  std::vector<std::unique_ptr<blink::URLLoaderThrottle>>
  CreateURLLoaderThrottles(
      const network::ResourceRequest &request,
      content::BrowserContext *browser_context,
      const base::RepeatingCallback<content::WebContents *()> &wc_getter,
      content::NavigationUIData *navigation_ui_data,
      content::FrameTreeNodeId frame_tree_node_id,
      std::optional<int64_t> navigation_id) override;

  bool ShouldEnableStrictSiteIsolation() override;

  // Critique #19: Per-site V8 JIT/WASM & WebGL overrides (Vanadium SDSM model).
  bool IsJitDisabledForSite(content::BrowserContext *browser_context,
                            const GURL &site_url) override;

  bool AreV8OptimizationsEnabledForSite(
      content::BrowserContext *browser_context,
      const std::optional<base::SafeRef<content::ProcessSelectionUserData>>
          &process_selection_user_data,
      const GURL &site_url) override;

  void OverrideWebPreferences(content::WebContents *web_contents,
                              content::SiteInstance &main_frame_site,
                              blink::web_pref::WebPreferences *prefs) override;

  void ConfigureNetworkContextParams(
      content::BrowserContext *context,
      bool in_memory,
      const base::FilePath &relative_partition_path,
      network::mojom::NetworkContextParams *network_context_params,
      cert_verifier::mojom::CertVerifierCreationParams
          *cert_verifier_creation_params) override;
};

// ContentMainDelegate configuring ungoogled + profile-specific switches
// (full, trimmed, hardened-no-jit), ResourceBundle, and external-loop
// BrowserMainRunner initialization for Linux & Android.
class PbContentMainDelegate final : public content::ContentMainDelegate {
 public:
  PbContentMainDelegate();
  ~PbContentMainDelegate() override;

  std::optional<int> BasicStartupComplete() override;
  void PreSandboxStartup() override;
  std::variant<int, content::MainFunctionParams> RunProcess(
      const std::string &process_type,
      content::MainFunctionParams main_function_params) override;
  content::ContentClient *CreateContentClient() override;
  content::ContentBrowserClient *CreateContentBrowserClient() override;

  void ShutdownBrowserRunner();

 private:
  void InitializeResourceBundle();

  std::unique_ptr<PbContentClient> content_client_;
  std::unique_ptr<PbContentBrowserClient> browser_client_;
  std::unique_ptr<content::BrowserMainRunner> browser_runner_;
};

// Owns one WebContents tab + off-screen RGBA8888 surface snapshot + input routing.
class PbContentTab final : public content::WebContentsObserver {
 public:
  PbContentTab(content::BrowserContext *ctx, const std::string &url, int width,
               int height, const std::string &container_key);
  ~PbContentTab() override;

  void Resize(int width, int height);
  void SetBackground(bool hidden, bool freeze);
  void LoadUrl(const std::string &url);
  void GoBack();
  void GoForward();
  void Reload();
  void Stop();
  void SetZoom(int zoom_percent);
  void Find(const char *query, int forward, int match_case, int find_next);
  void StopFind();
  void MouseMove(int x, int y, int leave);
  void MouseButton(int x, int y, int button, int mouse_up, int click_count);
  void MouseWheel(int x, int y, int dx, int dy);
  void Key(int windows_vk, uint32_t mods, int is_down);
  void Char(uint32_t codepoint);
  void RequestFrameReadback();

  bool PollState(pb_engine_tab_state *out);
  bool CopyRgba(uint8_t *dst, size_t cap, int *out_w, int *out_h,
                uint64_t *out_rev);

  // content::WebContentsObserver:
  void DidStartLoading() override;
  void DidStopLoading() override;
  void TitleWasSet(content::NavigationEntry *entry) override;
  void DidFinishNavigation(content::NavigationHandle *handle) override;

  void SetAppId(uint64_t id) { app_tab_id_ = id; }
  content::WebContents *web_contents() const { return web_contents_.get(); }

 private:
  content::RenderWidgetHost *GetRenderWidgetHost() const;
  void OnFrameCaptured(const SkBitmap &bitmap);
  void OnFrameCaptureFailed();

  std::unique_ptr<content::WebContents> web_contents_;
#if defined(USE_AURA)
  std::unique_ptr<aura::WindowTreeHost> host_;
#endif
  std::string container_key_;
  uint64_t app_tab_id_ = 0;
  int width_ = 800;
  int height_ = 600;
  int mouse_mods_ = 0;
  bool bg_hidden_ = false;
  bool bg_frozen_ = false;

  std::mutex mu_;
  pb_engine_tab_state state_{};
  std::vector<uint8_t> rgba_;
  std::atomic<bool> capture_in_flight_{false};
};

} // namespace pb_content

#endif // PB_CONTENT_EMBEDDER_H_
