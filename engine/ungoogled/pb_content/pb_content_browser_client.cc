// SPDX-License-Identifier: AGPL-3.0-only
// pb_content_browser_client.cc: BrowserContext (per-container StoragePartition)
// and ContentBrowserClient enforcing ETP tracker blocking, HTTPS-Only, DNT/GPC,
// Referer trimming, and Progressive Browser's shared 3-layer pb_image_filter.h.
#include "pb_content_embedder.h"

#include <cstring>
#include <string>

#include "content/public/browser/site_instance.h"
#include "net/base/net_errors.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/proxy_resolution/proxy_config.h"
#include "net/proxy_resolution/proxy_config_with_annotation.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/http_request_headers_update_params.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/mojom/network_context.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "third_party/blink/public/common/loader/url_loader_throttle.h"
#include "third_party/blink/public/common/web_preferences/web_preferences.h"
#include "third_party/blink/public/mojom/loader/resource_load_info.mojom-shared.h"
#include "url/gurl.h"

#include "pb_ext_content.h"
#include "pb_filter_list.h"
#include "pb_image_filter.h"
#include "pb_librejs.h"
#include "pb_net_guard.h"

namespace pb_content {

PbPrivacyCounters &GetPrivacyCounters() {
  static PbPrivacyCounters counters;
  return counters;
}

void ResetPrivacyCounters() {
  auto &c = GetPrivacyCounters();
  c.blocked_trackers.store(0, std::memory_order_relaxed);
  c.blocked_images.store(0, std::memory_order_relaxed);
  c.https_upgrades.store(0, std::memory_order_relaxed);
  c.blocked_local_requests.store(0, std::memory_order_relaxed);
  c.stripped_tracking_params.store(0, std::memory_order_relaxed);
  c.librejs_free_scripts.store(0, std::memory_order_relaxed);
  c.librejs_blocked_scripts.store(0, std::memory_order_relaxed);
}

namespace {
std::mutex g_pb_audit_mu;
pb_net_audit_ring g_pb_audit_ring{};
} // namespace

int ReloadFilterLists(const char *filters_dir) {
  return static_cast<int>(pb_fl_global_load_dir(filters_dir));
}

int FilterRuleCount() {
  return static_cast<int>(pb_fl_global_rule_count());
}

void RecordAuditEvent(const char *reason, const char *url) {
  std::lock_guard<std::mutex> lock(g_pb_audit_mu);
  pb_net_audit_record_ring(&g_pb_audit_ring, reason, url);
}

int CopyRecentAuditEvents(pb_engine_audit_entry *out, int max_count) {
  if (!out || max_count <= 0)
    return 0;
  pb_net_audit_entry tmp[PB_NET_AUDIT_CAP];
  const int cap = max_count < PB_NET_AUDIT_CAP ? max_count : PB_NET_AUDIT_CAP;
  int n = 0;
  {
    std::lock_guard<std::mutex> lock(g_pb_audit_mu);
    n = pb_net_audit_copy_recent(&g_pb_audit_ring, tmp, cap);
  }
  for (int i = 0; i < n; ++i) {
    out[i].seq = tmp[i].seq;
    std::snprintf(out[i].reason, sizeof(out[i].reason), "%s", tmp[i].reason);
    std::snprintf(out[i].host, sizeof(out[i].host), "%s", tmp[i].host);
  }
  return n;
}

void ClearAuditEvents() {
  std::lock_guard<std::mutex> lock(g_pb_audit_mu);
  pb_net_audit_clear_ring(&g_pb_audit_ring);
}

namespace {

bool IsTrackerHost(std::string_view host, int level) {
  if (level <= 0 || host.empty())
    return false;
  std::string h(host);
  return pb_net_is_tracker_host(h.c_str(), level) != 0;
}

unsigned int ResourceTypeBit(int rt) {
  switch (static_cast<blink::mojom::ResourceType>(rt)) {
  case blink::mojom::ResourceType::kMainFrame: return PB_DNR_RT_MAIN_FRAME;
  case blink::mojom::ResourceType::kSubFrame: return PB_DNR_RT_SUB_FRAME;
  case blink::mojom::ResourceType::kStylesheet: return PB_DNR_RT_STYLESHEET;
  case blink::mojom::ResourceType::kScript:
  case blink::mojom::ResourceType::kWorker:
  case blink::mojom::ResourceType::kSharedWorker:
  case blink::mojom::ResourceType::kServiceWorker: return PB_DNR_RT_SCRIPT;
  case blink::mojom::ResourceType::kImage: return PB_DNR_RT_IMAGE;
  case blink::mojom::ResourceType::kFontResource: return PB_DNR_RT_FONT;
  case blink::mojom::ResourceType::kXhr: return PB_DNR_RT_XMLHTTPREQUEST;
  case blink::mojom::ResourceType::kPing: return PB_DNR_RT_PING;
  case blink::mojom::ResourceType::kMedia: return PB_DNR_RT_MEDIA;
  default: return PB_DNR_RT_OTHER;
  }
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
    const bool is_prefetch =
        request->resource_type ==
        static_cast<int>(blink::mojom::ResourceType::kPrefetch);
    is_main_frame_ = is_main_frame;
    last_url_ = url.spec();

    // 0. Global Offline Mode kill-switch (#39) & External Protocol blocker (#38).
    if (pb_net_is_offline_blocked(url.spec().c_str(), &pol_)) {
      RecordAuditEvent("offline-mode", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_INTERNET_DISCONNECTED,
                                 "PB-Content strict Offline Mode");
      return;
    }
    if (pb_net_is_blocked_external_scheme(url.spec().c_str(), &pol_)) {
      RecordAuditEvent("external-proto", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked external protocol scheme");
      return;
    }
    if (pb_net_url_has_embedded_credentials(url.spec().c_str(), &pol_)) {
      RecordAuditEvent("url-creds", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked embedded URL credentials");
      return;
    }

    // 0a. Block public -> loopback / RFC1918 / 0.0.0.0 probes (Critique #1)
    // and passive mixed content http:// on https:// pages (#38).
    std::string initiator_url;
    if (request->request_initiator && !request->request_initiator->opaque()) {
      initiator_url = request->request_initiator->GetURL().spec();
    } else if (request->referrer.is_valid()) {
      initiator_url = request->referrer.spec();
    }
    initiator_url_ = initiator_url;
    if (pb_net_is_mixed_content(initiator_url.c_str(), url.spec().c_str(),
                                is_main_frame ? 1 : 0, &pol_)) {
      RecordAuditEvent("mixed-content", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked passive mixed content");
      return;
    }
    if (pb_net_should_block_local_access(initiator_url.c_str(),
                                         url.spec().c_str(),
                                         is_main_frame ? 1 : 0, &pol_)) {
      RecordAuditEvent("localhost-lna", url.spec().c_str());
      GetPrivacyCounters().blocked_local_requests.fetch_add(
          1, std::memory_order_relaxed);
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked public->local/LAN access");
      return;
    }

    // 0a1. HTTPS-Only mode upgrade on main-frame http:// navigations.
    if (is_main_frame && pol_.https_only && url.SchemeIs("http") &&
        pb_net_classify_host_name(url.host().c_str()) == PB_HOST_PUBLIC &&
        !url.DomainIs("onion")) {
      GURL::Replacements rep;
      rep.SetSchemeStr("https");
      GURL upgraded = url.ReplaceComponents(rep);
      if (upgraded.is_valid()) {
        request->url = upgraded;
        last_url_ = upgraded.spec();
        GetPrivacyCounters().https_upgrades.fetch_add(
            1, std::memory_order_relaxed);
      }
    }

    // 0a1b. Block hyperlink auditing (<a ping> / navigator.sendBeacon kPing).
    if (pol_.block_hyperlink_auditing &&
        static_cast<blink::mojom::ResourceType>(request->resource_type) ==
            blink::mojom::ResourceType::kPing) {
      RecordAuditEvent("hyperlink-ping", url.spec().c_str());
      GetPrivacyCounters().blocked_trackers.fetch_add(
          1, std::memory_order_relaxed);
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked hyperlink auditing ping");
      return;
    }

    // 0a2. Block background CSP/Reporting POST violation beacons (#26).
    if (pol_.block_csp_reports) {
      const std::string ctype =
          request->headers.GetHeader(net::HttpRequestHeaders::kContentType)
              .value_or(std::string());
      if (pb_net_is_csp_report_request(ctype.c_str(), &pol_)) {
        RecordAuditEvent("csp-report", url.spec().c_str());
        delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                   "PB-Content blocked CSP report beacon");
        return;
      }
    }

    // 0b. Block speculative prefetch / prerender requests (Critique #2).
    const std::string sec_purpose =
        request->headers.GetHeader("Sec-Purpose").value_or(std::string());
    const std::string purpose =
        request->headers.GetHeader("Purpose").value_or(std::string());
    if (pb_net_is_speculative_request(sec_purpose.c_str(), purpose.c_str(),
                                      is_prefetch ? 1 : 0, &pol_)) {
      RecordAuditEvent("speculation", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked speculative prefetch");
      return;
    }

    // 0c. Strip link-decoration tracking params & unwrap bounce redirects (#5).
    if (is_main_frame && pol_.strip_tracking_params) {
      char cleaned[2048];
      const int stripped = pb_net_clean_url(request->url.spec().c_str(),
                                            cleaned, sizeof(cleaned), &pol_);
      if (stripped > 0) {
        GURL clean_gurl(cleaned);
        if (clean_gurl.is_valid()) {
          request->url = clean_gurl;
          last_url_ = clean_gurl.spec();
          GetPrivacyCounters().stripped_tracking_params.fetch_add(
              stripped, std::memory_order_relaxed);
        }
      }
    }

    // 0d. PB-GeckoExt MV3 DeclarativeNetRequest evaluation (block/redirect/upgrade).
    {
      char redir[2048] = "";
      const int dnr_act = ExtEvalDnrRequest(
          request->url.spec().c_str(), initiator_url.c_str(),
          ResourceTypeBit(request->resource_type), redir, sizeof(redir));
      if (dnr_act == PB_DNR_BLOCK) {
        RecordAuditEvent("ext-dnr", request->url.spec().c_str());
        GetPrivacyCounters().blocked_trackers.fetch_add(
            1, std::memory_order_relaxed);
        delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                   "PB-Content PB-GeckoExt DNR block");
        return;
      } else if ((dnr_act == PB_DNR_REDIRECT ||
                  dnr_act == PB_DNR_UPGRADE_SCHEME) &&
                 redir[0] != '\0') {
        GURL rg(redir);
        if (rg.is_valid()) {
          request->url = rg;
          last_url_ = rg.spec();
        }
      }
    }

    // 1. ETP tracker blocking (368 FNV-1a hashed domains) & native ABP/hosts filter list.
    const int etp =
        pol_.tracking_protection == 3
            ? (pol_.block_tracking_content ? 1 : 0)
            : pol_.tracking_protection;
    if (!is_main_frame && IsTrackerHost(request->url.host(), etp)) {
      RecordAuditEvent("tracker", request->url.spec().c_str());
      GetPrivacyCounters().blocked_trackers.fetch_add(
          1, std::memory_order_relaxed);
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content ETP tracker block");
      return;
    }
    if (pb_fl_global_should_block(request->url.spec().c_str(),
                                  initiator_url.c_str(),
                                  ResourceTypeBit(request->resource_type))) {
      RecordAuditEvent("filter-list", request->url.spec().c_str());
      GetPrivacyCounters().blocked_trackers.fetch_add(
          1, std::memory_order_relaxed);
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content native ABP/hosts filter block");
      return;
    }

    // 1a. GNU LibreJS-compatible Free JavaScript license gate.
    if (!is_main_frame && pol_.librejs_mode > 0 &&
        static_cast<blink::mojom::ResourceType>(request->resource_type) ==
            blink::mojom::ResourceType::kScript) {
      if (pb_librejs_url_known_free(request->url.spec().c_str())) {
        GetPrivacyCounters().librejs_free_scripts.fetch_add(
            1, std::memory_order_relaxed);
      } else {
        RecordAuditEvent(pol_.librejs_mode >= 2 ? "librejs-block"
                                                : "librejs-audit",
                         request->url.spec().c_str());
        GetPrivacyCounters().librejs_blocked_scripts.fetch_add(
            1, std::memory_order_relaxed);
        if (pol_.librejs_mode >= 2) {
          delegate_->CancelWithError(
              net::ERR_BLOCKED_BY_CLIENT,
              "PB-Content LibreJS blocked non-free script");
          return;
        }
      }
    }

    // 1b. Built-in uMatrix-grade 1st/3rd-party x resource-type firewall (#22).
    if (!is_main_frame && pol_.matrix_firewall_enabled) {
      pb_resource_type pb_rt = PB_RES_OTHER;
      if (url.SchemeIsWSOrWSS()) {
        pb_rt = PB_RES_WEBSOCKET;
      } else {
        switch (static_cast<blink::mojom::ResourceType>(request->resource_type)) {
        case blink::mojom::ResourceType::kMainFrame: pb_rt = PB_RES_MAIN_FRAME; break;
        case blink::mojom::ResourceType::kSubFrame: pb_rt = PB_RES_SUB_FRAME; break;
        case blink::mojom::ResourceType::kScript:
        case blink::mojom::ResourceType::kWorker:
        case blink::mojom::ResourceType::kSharedWorker:
        case blink::mojom::ResourceType::kServiceWorker: pb_rt = PB_RES_SCRIPT; break;
        case blink::mojom::ResourceType::kXhr: pb_rt = PB_RES_XHR; break;
        case blink::mojom::ResourceType::kFontResource: pb_rt = PB_RES_FONT; break;
        case blink::mojom::ResourceType::kMedia: pb_rt = PB_RES_MEDIA; break;
        case blink::mojom::ResourceType::kImage: pb_rt = PB_RES_IMAGE; break;
        case blink::mojom::ResourceType::kStylesheet: pb_rt = PB_RES_STYLESHEET; break;
        default: pb_rt = PB_RES_OTHER; break;
        }
      }
      if (pb_net_matrix_should_block(initiator_url.c_str(), url.spec().c_str(),
                                     pb_rt, &pol_)) {
        RecordAuditEvent("matrix-3p", url.spec().c_str());
        delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                   "PB-Content matrix firewall block");
        return;
      }
    }

    // 1c. Granular remote WebFonts policy (#81).
    if (!is_main_frame &&
        static_cast<blink::mojom::ResourceType>(request->resource_type) ==
            blink::mojom::ResourceType::kFontResource &&
        pb_net_should_block_remote_font(initiator_url.c_str(),
                                        url.spec().c_str(), PB_RES_FONT,
                                        &pol_)) {
      RecordAuditEvent("remote-font", url.spec().c_str());
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content remote WebFonts policy");
      return;
    }

    // 2. Shared 3-layer image filter: Layer 1 (URL/extension) & Layer 2 (Accept).
    if (is_image && pb_image_filter_is_active(&pol_)) {
      if (pb_image_filter_should_block_url(request->url.spec().c_str(),
                                           PB_IMG_REQ_IMAGE, &pol_)) {
        RecordAuditEvent("image-filter", request->url.spec().c_str());
        GetPrivacyCounters().blocked_images.fetch_add(
            1, std::memory_order_relaxed);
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

    // 3. Privacy headers: DNT, Sec-GPC, Referer trimming, & strip Privacy Sandbox (#6),
    // high-entropy UA-CH (#10), Compression Dictionary (#23), and X-Client-Data (#34).
    static constexpr const char *kStripReqHeaders[] = {
        "Sec-Browsing-Topics",
        "Attribution-Reporting-Eligible",
        "Sec-Private-State-Token",
        "Sec-Shared-Storage-Data-Origin",
        "Sec-CH-UA-Full-Version-List",
        "Sec-CH-UA-Full-Version",
        "Sec-CH-UA-Platform-Version",
        "Sec-CH-UA-Arch",
        "Sec-CH-UA-Model",
        "Sec-CH-UA-Bitness",
        "Sec-CH-UA-WoW64",
        "Sec-CH-UA-Form-Factors",
        "Available-Dictionary",
        "Dictionary-ID",
        "X-Client-Data",
        "Sec-WebSocket-Extensions",
    };
    for (const char *hdr : kStripReqHeaders) {
      if (pb_net_should_strip_request_header(hdr, &pol_) ||
          pb_net_should_strip_ws_deflate_header(hdr, &pol_)) {
        request->headers.RemoveHeader(hdr);
      }
    }
    // #56: Strip 3P conditional cache validators (ETag/If-None-Match supercookies).
    if (!is_main_frame && pol_.strip_3p_etag) {
      for (const char *chdr : {"If-None-Match", "If-Modified-Since"}) {
        if (pb_net_should_strip_3p_cache_header(initiator_url.c_str(),
                                                url.spec().c_str(), 0, chdr,
                                                &pol_)) {
          request->headers.RemoveHeader(chdr);
        }
      }
    }
    if (pol_.send_dnt) {
      request->headers.SetHeader("DNT", "1");
    }
    if (pol_.send_gpc) {
      request->headers.SetHeader("Sec-GPC", "1");
    }
    if (pb_net_should_inject_upgrade_insecure(url.spec().c_str(), &pol_)) {
      request->headers.SetHeader("Upgrade-Insecure-Requests", "1");
    }
    if (pol_.trim_referer == 2) {
      request->referrer = GURL();
    } else if (pol_.trim_referer == 1 && request->referrer.is_valid() &&
               request->referrer.host() != url.host()) {
      request->referrer = request->referrer.DeprecatedGetOriginAsURL();
    }
    is_image_ = is_image;
  }

  void WillRedirectRequest(
      net::RedirectInfo *redirect_info,
      const network::mojom::URLResponseHead &response_head,
      bool *defer,
      network::HttpRequestHeadersUpdateParams *headers_update_params) override {
    (void)response_head;
    (void)defer;
    if (!redirect_info)
      return;
    const std::string target = redirect_info->new_url.spec();
    if (pb_net_is_offline_blocked(target.c_str(), &pol_)) {
      delegate_->CancelWithError(net::ERR_INTERNET_DISCONNECTED,
                                 "PB-Content strict Offline Mode");
      return;
    }
    if (pb_net_is_blocked_external_scheme(target.c_str(), &pol_)) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked external redirect scheme");
      return;
    }
    if (pb_net_url_has_embedded_credentials(target.c_str(), &pol_)) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked redirect with credentials");
      return;
    }
    if (pb_net_should_block_local_access(last_url_.c_str(), target.c_str(),
                                         is_main_frame_ ? 1 : 0, &pol_)) {
      delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT,
                                 "PB-Content blocked redirect to local/LAN");
      return;
    }
    // #24: Strip Authorization headers when redirected across origins.
    if (headers_update_params &&
        pb_net_should_strip_auth_on_redirect(last_url_.c_str(), target.c_str(),
                                             &pol_)) {
      headers_update_params->RemoveHeader("Authorization");
      headers_update_params->RemoveHeader("Proxy-Authorization");
    }
    if (is_main_frame_ && pol_.strip_tracking_params) {
      char cleaned[2048];
      if (pb_net_clean_url(target.c_str(), cleaned, sizeof(cleaned), &pol_) >
          0) {
        GURL clean_gurl(cleaned);
        if (clean_gurl.is_valid()) {
          redirect_info->new_url = clean_gurl;
        }
      }
    }
    last_url_ = redirect_info->new_url.spec();
  }

  void WillProcessResponse(const GURL &response_url,
                           network::mojom::URLResponseHead *response_head,
                           bool *defer) override {
    (void)response_url;
    (void)defer;
    if (!response_head || !response_head->headers)
      return;
    // Strip NEL, Report-To, Reporting-Endpoints, Speculation-Rules (#2),
    // Alt-Svc (#3), Privacy Sandbox (#6), UA-CH (#10), Compression Dict (#23),
    // and Origin-Trial / X-Client-Data (#34).
    static constexpr const char *kStripHeaders[] = {
        "NEL",
        "Report-To",
        "Reporting-Endpoints",
        "Speculation-Rules",
        "Alt-Svc",
        "Observe-Browsing-Topics",
        "Attribution-Reporting-Register-Source",
        "Attribution-Reporting-Register-Trigger",
        "Attribution-Reporting-Register-OS-Source",
        "Attribution-Reporting-Register-OS-Trigger",
        "Shared-Storage-Write",
        "Accept-CH",
        "Critical-CH",
        "Use-As-Dictionary",
        "Origin-Trial",
        "X-Client-Data",
        "No-Vary-Search",
        "Link",
        "Server-Timing",
    };
    for (const char *hdr : kStripHeaders) {
      if (pb_net_should_strip_response_header(hdr, &pol_) ||
          pb_net_should_strip_no_vary_search(hdr, &pol_) ||
          pb_net_should_strip_link_header(hdr, &pol_) ||
          pb_net_should_strip_server_timing(hdr, &pol_)) {
        response_head->headers->RemoveHeader(hdr);
      }
    }
    // #72: Clamp site-controlled Referrer-Policy relaxation headers.
    if (pol_.disallow_cross_site_referrer_relax) {
      if (auto rval = response_head->headers->GetNormalizedHeader("Referrer-Policy")) {
        if (pb_net_should_clamp_referrer_header_value(rval->c_str(), &pol_)) {
          response_head->headers->SetHeader(
              "Referrer-Policy", "strict-origin-when-cross-origin");
        }
      }
    }
    // #83: Inject defensive baseline CSP on main frames omitting CSP.
    if (is_main_frame_ && pol_.inject_baseline_csp) {
      const int has_csp =
          response_head->headers->HasHeader("Content-Security-Policy") ? 1 : 0;
      if (const char *bcsp = pb_net_baseline_csp_value(1, has_csp, &pol_)) {
        response_head->headers->SetHeader("Content-Security-Policy", bcsp);
      }
    }
    // #40: Enforce X-Content-Type-Options: nosniff on subresources.
    if (!is_main_frame_ && pol_.force_nosniff &&
        !response_head->headers->HasHeader("X-Content-Type-Options")) {
      response_head->headers->SetHeader("X-Content-Type-Options", "nosniff");
    }
    // #56: Strip 3P ETag / Last-Modified cache supercookies on subresources.
    if (!is_main_frame_ && pol_.strip_3p_etag) {
      const std::string resp_url = response_url.spec();
      for (const char *chdr : {"ETag", "Last-Modified"}) {
        if (pb_net_should_strip_3p_cache_header(initiator_url_.c_str(),
                                                resp_url.c_str(), 0, chdr,
                                                &pol_)) {
          response_head->headers->RemoveHeader(chdr);
        }
      }
    }
    // #56: Optional strict Cross-Origin-Opener-Policy: same-origin on main frames.
    if (is_main_frame_ && pol_.enforce_coop_same_origin &&
        !response_head->headers->HasHeader("Cross-Origin-Opener-Policy")) {
      response_head->headers->SetHeader("Cross-Origin-Opener-Policy",
                                        "same-origin");
    }
    if (!is_image_)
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
  bool is_main_frame_ = false;
  std::string last_url_;
  std::string initiator_url_;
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

bool PbContentBrowserClient::IsJitDisabledForSite(
    content::BrowserContext *browser_context, const GURL &site_url) {
  (void)browser_context;
#if PB_CONTENT_JITLESS
  (void)site_url;
  return true;
#else
  const pb_engine_policy pol = SnapshotPolicy();
  return pb_net_is_jit_disabled_for_url(
             site_url.is_valid() ? site_url.spec().c_str() : "", &pol) != 0;
#endif
}

bool PbContentBrowserClient::AreV8OptimizationsEnabledForSite(
    content::BrowserContext *browser_context,
    const std::optional<base::SafeRef<content::ProcessSelectionUserData>>
        &process_selection_user_data,
    const GURL &site_url) {
  (void)process_selection_user_data;
  return !IsJitDisabledForSite(browser_context, site_url);
}

void PbContentBrowserClient::OverrideWebPreferences(
    content::WebContents *web_contents,
    content::SiteInstance &main_frame_site,
    blink::web_pref::WebPreferences *prefs) {
  content::ContentBrowserClient::OverrideWebPreferences(
      web_contents, main_frame_site, prefs);
  if (!prefs)
    return;
  const pb_engine_policy pol = SnapshotPolicy();
  prefs->javascript_enabled = (pol.javascript_enabled != 0);
  GURL site_url;
  if (web_contents) {
    site_url = web_contents->GetLastCommittedURL();
    if (!site_url.is_valid())
      site_url = web_contents->GetVisibleURL();
  }
  if (pb_net_is_webgl_disabled_for_url(
          site_url.is_valid() ? site_url.spec().c_str() : "", &pol)) {
    prefs->webgl1_enabled = false;
    prefs->webgl2_enabled = false;
  }
}

void PbContentBrowserClient::ConfigureNetworkContextParams(
    content::BrowserContext *context,
    bool in_memory,
    const base::FilePath &relative_partition_path,
    network::mojom::NetworkContextParams *network_context_params,
    cert_verifier::mojom::CertVerifierCreationParams
        *cert_verifier_creation_params) {
  content::ContentBrowserClient::ConfigureNetworkContextParams(
      context, in_memory, relative_partition_path, network_context_params,
      cert_verifier_creation_params);
  if (!network_context_params)
    return;

  const pb_engine_policy pol = SnapshotPolicy();
  network_context_params->enable_referrers = (pol.trim_referer < 2);

  // Per-container proxy override (Critique #4) with fail-closed semantics.
  const std::string container_key = ConsumePendingPartitionContainer();
  const char *crule = pb_net_container_proxy_rule(&pol, container_key.c_str());
  if (crule && crule[0] != '\0') {
    if (pb_ng_strcaseeq(crule, "direct")) {
      network_context_params->initial_proxy_config =
          net::ProxyConfigWithAnnotation::CreateDirect();
    } else {
      net::ProxyConfig cfg;
      cfg.proxy_rules().ParseFromString(crule);
      if (!pol.proxy_fail_closed && pol.proxy_bypass_list[0] != '\0') {
        cfg.proxy_rules().bypass_rules.ParseFromString(pol.proxy_bypass_list);
      }
      network_context_params->initial_proxy_config =
          net::ProxyConfigWithAnnotation(cfg, MISSING_TRAFFIC_ANNOTATION);
    }
  } else if (pol.proxy_mode == 3 && pol.proxy_server[0] != '\0') {
    net::ProxyConfig cfg;
    cfg.proxy_rules().ParseFromString(pol.proxy_server);
    if (pol.proxy_bypass_list[0] != '\0') {
      cfg.proxy_rules().bypass_rules.ParseFromString(pol.proxy_bypass_list);
    }
    network_context_params->initial_proxy_config =
        net::ProxyConfigWithAnnotation(cfg, MISSING_TRAFFIC_ANNOTATION);
  } else if (pol.proxy_mode == 4 && pol.proxy_pac_url[0] != '\0') {
    net::ProxyConfig cfg =
        net::ProxyConfig::CreateFromCustomPacURL(GURL(pol.proxy_pac_url));
    if (pol.proxy_fail_closed) {
      cfg.set_pac_mandatory(true);
    }
    network_context_params->initial_proxy_config =
        net::ProxyConfigWithAnnotation(cfg, MISSING_TRAFFIC_ANNOTATION);
  }
}

} // namespace pb_content
