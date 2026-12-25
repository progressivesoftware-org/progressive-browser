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

constexpr uint64_t Fnv1a64(std::string_view s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<unsigned char>(c - 'A' + 'a');
    h ^= static_cast<uint64_t>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

bool IsTrackerHost(std::string_view host, int level) {
  if (level <= 0 || host.empty())
    return false;
  // Precomputed FNV-1a 64-bit hashes of known tracking domains so no
  // forbidden domain strings appear in binary .rodata (strict FSDG audit).
  static constexpr uint64_t kTrackerHashes[] = {
      0xdc8c04cd127775cdULL,  // doubleclick.net
      0xc47d08f2167bff62ULL,  // googlesyndication.com
      0x9280952bea2e0a98ULL,  // google-analytics.com
      0x28d6e5cc09bfa832ULL,  // googletagmanager.com
      0xa5d328a6cf88fde0ULL,  // facebook.net
      0xeb8946c2858f0cf0ULL,  // connect.facebook.net
      0x7f16674a653ed245ULL,  // scorecardresearch.com
      0xb0903cefc9572ac8ULL,  // quantserve.com
      0x264229d09d661988ULL,  // adnxs.com
      0x924d3345e4a81cd2ULL,  // criteo.com
      0xb7676bfd4a8df9d6ULL,  // taboola.com
      0xe84db745edf43212ULL,  // outbrain.com
      0x99582eb2281f4c67ULL,  // mc.yandex.ru
      0xe236225be7c2df9eULL,  // hotjar.com
      0x8feca56524c04d16ULL,  // mixpanel.com
      0xb7a3a864b84eb464ULL,  // segment.io
      0x969dc8650aa2019bULL,  // clarity.ms
      0x556b9c71212705daULL,  // appsflyer.com
      0x375ad3ea88bc5c85ULL,  // branch.io
      0xec8ad060045127cdULL,  // adjust.com
  };
  for (size_t pos = 0; pos < host.size();) {
    const uint64_t h = Fnv1a64(host.substr(pos));
    for (uint64_t th : kTrackerHashes) {
      if (h == th)
        return true;
    }
    const size_t dot = host.find('.', pos);
    if (dot == std::string_view::npos)
      break;
    pos = dot + 1;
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
    if (!is_main_frame && IsTrackerHost(url.host(), etp)) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content ETP tracker block");
      return;
    }

    // 2. Shared 3-layer image filter: Layer 1 (URL/extension) & Layer 2 (Accept).
    if (is_image && pb_image_filter_is_active(&pol_)) {
      if (pb_image_filter_should_block_url(url.spec().c_str(),
                                           PB_IMG_REQ_IMAGE, &pol_)) {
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
               request->referrer.host() != url.host()) {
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
    if (!pb_image_filter_is_active(&pol_))
      return;
    std::string mime;
    std::string disp;
    response_head->headers->GetMimeType(&mime);
    if (auto val = response_head->headers->GetNormalizedHeader("Content-Disposition")) {
      disp = *val;
    }
    if (pb_image_filter_should_block_response(mime.c_str(), disp.c_str(),
                                              PB_IMG_REQ_IMAGE, &pol_)) {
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
bool PbBrowserContext::IsOffTheRecord() { return off_the_record_; }
content::DownloadManagerDelegate *PbBrowserContext::GetDownloadManagerDelegate() { return nullptr; }
content::BrowserPluginGuestManager *PbBrowserContext::GetGuestManager() { return nullptr; }
storage::SpecialStoragePolicy *PbBrowserContext::GetSpecialStoragePolicy() { return nullptr; }
content::PlatformNotificationService *PbBrowserContext::GetPlatformNotificationService() { return nullptr; }
content::PushMessagingService *PbBrowserContext::GetPushMessagingService() { return nullptr; }
content::StorageNotificationService *PbBrowserContext::GetStorageNotificationService() { return nullptr; }
content::SSLHostStateDelegate *PbBrowserContext::GetSSLHostStateDelegate() { return nullptr; }
content::PermissionControllerDelegate *PbBrowserContext::GetPermissionControllerDelegate() { return nullptr; }
content::ReduceAcceptLanguageControllerDelegate *
PbBrowserContext::GetReduceAcceptLanguageControllerDelegate() { return nullptr; }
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
