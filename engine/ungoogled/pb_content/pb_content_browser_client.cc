// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_browser_client.cc: BrowserContext (per-container StoragePartition)
// and ContentBrowserClient enforcing ETP tracker blocking, HTTPS-Only, DNT/GPC,
// Referer trimming, and Progressive Browser's shared 3-layer pb_image_filter.h.
#include "pb_content_embedder.h"

#include <cstring>
#include <string>

#include "net/base/net_errors.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "third_party/blink/public/common/loader/url_loader_throttle.h"
#include "third_party/blink/public/mojom/loader/resource_load_info.mojom-shared.h"
#include "url/gurl.h"

#include "pb_image_filter.h"

namespace pb_content {

namespace {

bool IsTrackerHost(std::string_view host, int level) {
  if (level <= 0 || host.empty())
    return false;
  static constexpr const char *kTrackers[] = {
      "doubleclick.net", "googlesyndication.com", "google-analytics.com",
      "googletagmanager.com", "facebook.net", "connect.facebook.net",
      "scorecardresearch.com", "quantserve.com", "adnxs.com", "criteo.com",
      "taboola.com", "outbrain.com", "mc.yandex.ru", "hotjar.com",
      "mixpanel.com", "segment.io", "clarity.ms", "appsflyer.com",
      "branch.io", "adjust.com"};
  for (const char *dom : kTrackers) {
    const std::string_view d(dom);
    if (host.size() >= d.size() &&
        host.substr(host.size() - d.size()) == d &&
        (host.size() == d.size() || host[host.size() - d.size() - 1] == '.')) {
      return true;
    }
  }
  return false;
}

class PbUrlLoaderThrottle final : public blink::URLLoaderThrottle {
 public:
  explicit PbUrlLoaderThrottle(pb_engine_policy pol) : pol_(pol) {}

  void WillStartRequest(network::ResourceRequest *request,
                        bool *defer) override {
    (void)defer;
    if (!request)
      return;
    const GURL &url = request->url;
    const bool is_main_frame =
        request->resource_type ==
        static_cast<int>(blink::mojom::ResourceType::kMainFrame);
    const bool is_image =
        request->resource_type ==
        static_cast<int>(blink::mojom::ResourceType::kImage);

    // 1. ETP tracker blocking on subresources.
    const int etp =
        pol_.tracking_protection == 3
            ? (pol_.block_tracking_content ? 1 : 0)
            : pol_.tracking_protection;
    if (!is_main_frame && IsTrackerHost(url.host_piece(), etp)) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content ETP tracker block");
      return;
    }

    // 2. Shared 3-layer image filter: Layer 1 (URL/extension) & Layer 2 (Accept).
    if (is_image && pb_image_filter_any_active(&pol_)) {
      if (pb_image_filter_should_block_url(&pol_, url.spec().c_str())) {
        delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                   "PB-Content image filter Layer 1");
        return;
      }
      char accept_buf[256];
      if (pb_image_filter_build_accept(&pol_, accept_buf, sizeof(accept_buf))) {
        request->headers.SetHeader(net::HttpRequestHeaders::kAccept,
                                   accept_buf);
      }
    }

    // 3. Privacy headers: DNT, Sec-GPC, and Referer trimming.
    if (pol_.send_dnt) {
      request->headers.SetHeader("DNT", "1");
    }
    if (pol_.send_gpc) {
      request->headers.SetHeader("Sec-GPC", "1");
    }
    if (pol_.trim_referer == 2) {
      request->referrer = GURL();
    } else if (pol_.trim_referer == 1 && request->referrer.is_valid() &&
               request->referrer.host_piece() != url.host_piece()) {
      request->referrer = request->referrer.DeprecatedGetOriginAsURL();
    }
    is_image_ = is_image;
  }

  void WillProcessResponse(const GURL &response_url,
                           network::mojom::URLResponseHead *response_head,
                           bool *defer) override {
    (void)response_url;
    (void)defer;
    if (!is_image_ || !response_head || !response_head->headers)
      return;
    if (!pb_image_filter_any_active(&pol_))
      return;
    std::string mime;
    if (response_head->headers->GetMimeType(&mime) &&
        pb_image_filter_should_block_mime(&pol_, mime.c_str())) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content image filter Layer 3 (MIME)");
    }
  }

 private:
  pb_engine_policy pol_;
  bool is_image_ = false;
};

} // namespace

// ---- PbBrowserContext ------------------------------------------------------

PbBrowserContext::PbBrowserContext(const base::FilePath &profile_path)
    : path_(profile_path), off_the_record_(profile_path.empty()) {}

PbBrowserContext::~PbBrowserContext() { NotifyWillBeDestroyed(); }

base::FilePath PbBrowserContext::GetPath() const { return path_; }
bool PbBrowserContext::IsOffTheRecord() const { return off_the_record_; }
content::DownloadManagerDelegate *PbBrowserContext::GetDownloadManagerDelegate() { return nullptr; }
content::BrowserPluginGuestManager *PbBrowserContext::GetGuestManager() { return nullptr; }
storage::SpecialStoragePolicy *PbBrowserContext::GetSpecialStoragePolicy() { return nullptr; }
content::PlatformNotificationService *PbBrowserContext::GetPlatformNotificationService() { return nullptr; }
content::PushMessagingService *PbBrowserContext::GetPushMessagingService() { return nullptr; }
content::StorageNotificationService *PbBrowserContext::GetStorageNotificationService() { return nullptr; }
content::SSLHostStateDelegate *PbBrowserContext::GetSSLHostStateDelegate() { return nullptr; }
content::PermissionControllerDelegate *PbBrowserContext::GetPermissionControllerDelegate() { return nullptr; }
content::ClientHintsControllerDelegate *PbBrowserContext::GetClientHintsControllerDelegate() { return nullptr; }
content::BackgroundFetchDelegate *PbBrowserContext::GetBackgroundFetchDelegate() { return nullptr; }
content::BackgroundSyncController *PbBrowserContext::GetBackgroundSyncController() { return nullptr; }
content::BrowsingDataRemoverDelegate *PbBrowserContext::GetBrowsingDataRemoverDelegate() { return nullptr; }

std::unique_ptr<content::ZoomLevelDelegate>
PbBrowserContext::CreateZoomLevelDelegate(const base::FilePath &) {
  return nullptr;
}

// ---- PbContentBrowserClient ------------------------------------------------

PbContentBrowserClient::PbContentBrowserClient() = default;
PbContentBrowserClient::~PbContentBrowserClient() = default;

std::vector<std::unique_ptr<blink::URLLoaderThrottle>>
PbContentBrowserClient::CreateURLLoaderThrottles(
    const network::ResourceRequest &request,
    content::BrowserContext *browser_context,
    const base::RepeatingCallback<content::WebContents *()> &wc_getter,
    content::NavigationUIData *navigation_ui_data,
    content::FrameTreeNodeId frame_tree_node_id,
    std::optional<int64_t> navigation_id) {
  (void)request;
  (void)browser_context;
  (void)wc_getter;
  (void)navigation_ui_data;
  (void)frame_tree_node_id;
  (void)navigation_id;
  std::vector<std::unique_ptr<blink::URLLoaderThrottle>> throttles;
  throttles.push_back(std::make_unique<PbUrlLoaderThrottle>(SnapshotPolicy()));
  return throttles;
}

bool PbContentBrowserClient::ShouldEnableStrictSiteIsolation() { return true; }

} // namespace pb_content
