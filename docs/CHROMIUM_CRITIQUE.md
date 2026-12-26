# Chromium Privacy, Security & Architecture Critique Catalog

Progressive Browser systematically catalogs mainstream Chromium design trade-offs
that sacrifice user privacy, security isolation, auditability, or resource control
for convenience or Google ecosystem alignment — and tracks every concrete mitigation
across our engine patches (`engine/ungoogled/patches/`), direct `//content/`
embedder (`engine/ungoogled/pb_content/`), pure-C11 runtime guards (`src/engine/`),
and Firefox-style C++26/Skia shell (`src/`).

Status legend:
- **DONE** — enforced by default in code/patches and verified in CI.
- **IN PROGRESS** — actively being implemented in the current hardening sprint.
- **PARTIAL** — baseline mitigation exists; deeper engine/UX hardening planned.
- **TODO** — cataloged and scheduled in sequential order.

---

## Already Resolved Baseline (Stage 1a / Stage 1b)

| ID | Chromium Trade-Off | Mitigation in Progressive Browser | Status |
| --- | --- | --- | --- |
| **B1** | Google binary toolchains (`depot_tools`, sysroots), non-free blobs, DRM/Widevine, Safe Browsing, Google APIs | Pure-FOSS GNU Guix/FSDG pipeline (`args.gn`, `prune_fsdg.py`, `audit_fsdg_sources.py`, `audit_domains.sh`), 14/14 unbundled Linux system libs, 0 forbidden domain hits | **DONE** |
| **B2** | Host OS keyring probing (KWallet, GNOME Keyring, Secret Portal) & host `~/.pki/nssdb` leakage | `0104-pb-disable-os-keyring.patch`, `0105-pb-profile-local-nssdb-and-key.patch`, local Primary Password AEAD vault (`vault.pbenc`, PBKDF2-HMAC-SHA256 310k + ChaCha20-Poly1305) | **DONE** |
| **B3** | Hyperlink auditing (`<a ping>`), `navigator.sendBeacon()`, legacy Client Hints (`dpr`, `device-memory`, `width`, `viewport-width`) | `0101-pb-disable-hyperlink-auditing.patch`, `0102-pb-disable-legacy-client-hints.patch`, `0103-pb-disable-beacon-api-by-default.patch` | **DONE** |
| **B4** | Baseline Canvas 2D, WebGL `UNMASKED_VENDOR`/`RENDERER`, `AudioBuffer`, `hardwareConcurrency`/`deviceMemory` fingerprinting | `0106-pb-fingerprint-canvas-noise.patch`, `0107-pb-fingerprint-webgl-audio-hardware.patch`, optional `TZ=UTC` spoofing | **DONE** |
| **B5** | Monolithic CEF / `//chrome` overhead & inability to ship lean or Zero-JIT/Zero-JS builds | Modular backends (`pb-nojs`, direct `//content/` `pb_content`, `cef`) + supply profiles (`full`, `trimmed`, `hardened-no-jit`) across Desktop Linux & pure-FOSS Android APKs | **DONE** |
| **B6** | No native per-format/per-extension image blocking | Shared 3-layer pure-C11 image filter (`src/engine/pb_image_filter.h`: pre-network URL/data-URI cancel, `Accept` negotiation, response `Content-Type`/`Content-Disposition` drop) | **DONE** |

---

## Sequential Hardening Backlog (#1 – #22)

### Block 1 — Network Stack (`//net`) & Protocol Leaks

| # | Critique | Threat / Architectural Flaw | Planned / Implemented Fix | Status |
| --- | --- | --- | --- | --- |
| **1** | **Public → Localhost / LAN / `0.0.0.0` access & port scanning** | Websites (e.g., 2025 Meta Pixel & Yandex Metrica Android localhost tracking, desktop LAN router scanning) bridge browser sessions to native apps or probe internal services via `fetch`, `WebSocket`, `<img>`, and WebRTC SDP munging, bypassing private mode and VPNs. | Shared pure-C11 `src/engine/pb_net_guard.h` enforcing default-deny from public origins to loopback (`127.0.0.0/8`, `::1`, `0.0.0.0`, `localhost`, `*.localhost`, hex/octal/decimal IPv4 tricks), RFC1918 (`10/8`, `172.16/12`, `192.168/16`), link-local (`169.254/16`, `fe80::/10`), CGNAT (`100.64/10`), ULA (`fc00::/7`), and IPv4-mapped IPv6 across `pb_content`, `cef_capi.c`, and `pb_nojs`, with `about:config` toggle (`network.pb.block_local_network_access`) and CI unit tests (`tests/test_pb_net_guard.c`). | **DONE** |
| **2** | **Speculation Rules, Prerender2, Early Hints (`103`), Prefetch/Preconnect, NEL / `Report-To`** | Chromium initiates network requests and prerenders pages *before* the user clicks, leaking intent, IP, and cookies; `NEL` / `Report-To` headers force out-of-band network diagnostics to third-party collectors. | `0108-pb-disable-speculation-prefetch-nel.patch` disabling Speculation Rules, Prerender2, Prefetch & SearchEnginePreconnect2 in Chromium 158 by default (`--pb-allow-speculation-rules` opt-in), `enable_reporting = false`, plus response-header stripping (`NEL`, `Report-To`, `Reporting-Endpoints`, `Speculation-Rules`) and prefetch blocking in `pb_net_guard.h` / `pb_content` / `cef_capi.c` (`network.pb.block_speculation_prefetch`). | **DONE** |
| **3** | **HSTS Supercookie (`TransportSecurity`), `Alt-Svc`/QUIC & TLS Session Resumption** | Dynamic HSTS entries persist on disk as both a forensic visit log and a cookie-surviving supercookie; TLS Session Tickets/PSK enable cross-session re-identification; `Alt-Svc`/QUIC can leak or bypass HTTP proxies via UDP. | `0109-pb-harden-tls-hsts-altsvc.patch` disabling TLS Session Resumption (`SSLClientSessionCache`), dynamic on-disk HSTS persistence (`TransportSecurityPersister`), and `Alt-Svc` caching (`HttpStreamFactory`) by default, plus `Alt-Svc` header stripping in `pb_content`, `SSL_SESS_CACHE_OFF` + `SSL_OP_NO_TICKET` in `pb-nojs`, and `--disable-quic` when proxied (`network.pb.harden_tls_hsts_altsvc`). | **DONE** |
| **4** | **No Per-Container Proxy & Fail-Closed Network Guarantee** | Multi-Account Containers isolate storage/cookies, but share a single global proxy/network stack; proxy errors can silently leak direct or UDP/QUIC traffic. | Per-container proxy rules (`personal`, `work`, `banking`, `shopping`) in `pb_engine_policy`, `pb.core`, `storage.cc`, `about:config` (`privacy.userContext.<name>.proxy`), `cef_capi.c` (`CefRequestContext`), and `pb_content` (`ConfigureNetworkContextParams()`), plus fail-closed `--disable-quic`, mandatory PAC, and `disable_non_proxied_udp` (`network.pb.proxy_fail_closed`). | **DONE** |
| **5** | **Link Decoration, Bounce Tracking & CNAME Cloaking** | Trackers propagate identity via URL query params (`fbclid`, `gclid`, `yclid`, `utm_*`, `mc_eid`, `ttclid`, etc.), multi-hop redirect chains, and first-party CNAME aliases (`metrics.site.com -> tracker.net`). | Deterministic query-parameter stripper (50+ tracking params + `utm_*`/`mtm_*`/`pk_*`), FNV-1a hashed bounce-tracker redirect unwrapper (with anti-localhost-SSRF guard), and 3xx bounce-cookie clearing in `pb_net_guard.h`, `pb_content`, `cef_capi.c`, and `pb_nojs` (`privacy.query_stripping.enabled`, `privacy.bounceTrackingProtection.enabled`). *(CNAME-uncloaking DNS API tracked for Stage 2 MV2 extensions.)* | **DONE** |

### Block 2 — Hostile & Bloated Chromium Web APIs

| # | Critique | Threat / Architectural Flaw | Planned / Implemented Fix | Status |
| --- | --- | --- | --- | --- |
| **6** | **Privacy Sandbox / Ad-Tech APIs in Blink** | `Topics`, `Protected Audience (FLEDGE)`, `Attribution Reporting`, `Shared Storage`, `Private Aggregation`, `Related Website Sets`, `Private State Tokens`, `FedCM` institutionalize ad profiling inside Blink. | `0110-pb-disable-privacy-sandbox-adtech.patch` demoting `TopicsAPI`, `AttributionReporting`, `PrivateStateTokens`, and `FedCm` off `"stable"` in Blink, disabling `kBrowsingTopics` and enabling `kLocalNetworkAccessChecksWebRTC` in Network Service, plus `--disable-features` and `pb_net_guard.h` request/response header stripping (`Sec-Browsing-Topics`, `Observe-Browsing-Topics`, `Attribution-Reporting-*`, `Sec-Private-State-Token`, `Shared-Storage-Write`). | **DONE** |
| **7** | **Project Fugu Hardware-Bridge APIs** | `WebUSB`, `WebBluetooth`, `WebHID`, `WebSerial`, `WebMIDI`, `WebNFC`, `Generic Sensor`, `Idle Detection`, `Compute Pressure`, `Keyboard Lock`, `Local Font Access`, `File System Access`, `Window Management` expose raw peripherals and expand sandbox-escape surface. | `0111-pb-disable-fugu-hardware-apis.patch` disabling `WebUSB`, `WebBluetooth`, `WebHID`, `Serial`, `WebNFC`, `ComputePressure`, `FontAccess` (Local Font Access), `FileSystemAccessLocal`, `WakeLock`, `IdleDetector`, `KeyboardLock`, and `WebMIDI` by default (`--pb-allow-fugu-apis` opt-in for runtime-gated Idle/KeyboardLock/WebMIDI). | **DONE** |
| **8** | **Hardware Attestation / Web Gatekeeping (DBSC, WEI, Digital Credentials)** | TPM-bound session credentials and attestation APIs create a path toward locking out forks, Linux, and unblessed clients. | `0112-pb-disable-attestation-dbsc.patch` disabling `kDeviceBoundSessions*` in `//net` and demoting `WebIdentityDigitalCredentials` & `DigitalGoods` off `"stable"` in Blink, plus `--disable-features=DeviceBoundSessions`. | **DONE** |
| **9** | **Built-in AI / Prompt API / Optimization Guide** | On-device LLM hooks shift heavy CPU/GPU costs onto users, introduce indirect prompt injection from web content, and bake model vendor lock-in into web standards. | `0113-pb-disable-builtin-ai-apis.patch` demoting `AIPromptAPI`, `AISummarizationAPI`, `TranslationAPI`, and `LanguageDetectionAPI` off `"stable"` on Linux/Android/desktop in Blink, plus `--disable-features`. | **DONE** |

### Block 3 — Deep Anti-Fingerprinting Hardening

| # | Critique | Threat / Architectural Flaw | Planned / Implemented Fix | Status |
| --- | --- | --- | --- | --- |
| **10** | **Modern UA Client Hints (`Sec-CH-UA-*`, `getHighEntropyValues()`)** | `0102` only covered legacy hints; `Sec-CH-UA-Full-Version-List`, `Platform-Version`, `Arch`, `Model`, `Bitness`, and `Accept-CH` remain active. | `0114-pb-fingerprint-ua-client-hints.patch` freezing `navigator.userAgentData.getHighEntropyValues()` by default (`--pb-disable-ua-ch-mask` opt-out) + `pb_net_guard.h` stripping `Accept-CH`/`Critical-CH` & `Sec-CH-UA-*` high-entropy headers under RFP. | **DONE** |
| **11** | **System Font Enumeration** | Installed Linux fonts are highly unique and enumerable via CSS + `measureText()` / `getBoundingClientRect()`. | `0115-pb-fingerprint-fonts-measuretext.patch` injecting deterministic per-session subpixel jitter into `CanvasRenderingContext2D.measureText()` (`TextMetrics::Update`), paired with Local Font Access removal in `0111`. | **DONE** |
| **12** | **ClientRects / DOMRect Subpixel Fingerprinting** | `getClientRects()`, `getBoundingClientRect()`, `Range.getClientRects()` leak subpixel font/DPI/OS geometry. | `0116-pb-fingerprint-client-rects.patch` injecting deterministic per-session `±1e-4` subpixel jitter in `Element::getClientRects`, `Element::GetBoundingClientRectForBinding`, and `Range::getBoundingClientRect` (`--pb-disable-client-rects-noise` opt-out). | **DONE** |
| **13** | **Deep WebGL & WebAudio Fingerprinting** | Beyond `UNMASKED_VENDOR`/`RENDERER`, ~50 WebGL `getParameter()` values, `getShaderPrecisionFormat()`, extensions, WebGL `readPixels()`, and `AnalyserNode` leak GPU/DSP identity. | `0117-pb-fingerprint-webgl-webaudio-deep.patch` normalizing WebGL capability parameters (`MAX_TEXTURE_SIZE`, `MAX_VERTEX_ATTRIBS`, etc.), adding `±1` LSB noise to WebGL `ReadPixelsHelper`, and adding `±1e-6` noise to `RealtimeAnalyser` (`GetFloatFrequencyData`/`GetFloatTimeDomainData`). | **DONE** |
| **14** | **Screen / Window Geometry, CSS Media Queries & Letterboxing** | `screen.width/height`, `availHeight` (leaks taskbar/DE height), `devicePixelRatio`, and `matchMedia` traits uniquely identify displays. | `0118-pb-fingerprint-screen-geometry.patch` masking `screen.availLeft/Top/Width/Height` to hide OS taskbar/panel dimensions + Tor/Mullvad-style `200×100` viewport letterboxing in `src/ui/window.cc` (`privacy.resistFingerprinting.letterboxing`). | **DONE** |
| **15** | **Timers, Refresh Rate & Quiet Entropy APIs** | `performance.now()`, `requestAnimationFrame` refresh rate, `speechSynthesis.getVoices()`, `keyboard.getLayoutMap()`, `enumerateDevices()`, `getGamepads()`, `MediaCapabilities`, `navigator.connection`, `getBattery()`, `Intl.*`. | `0119-pb-fingerprint-timers-and-quiet-apis.patch` quantizing `Performance::ClampTimeResolution` to `100 us` (`0.1 ms`) and neutralizing `speechSynthesis.getVoices()`, `keyboard.getLayoutMap()`, `NetworkInformation`, `BatteryManager`, and `navigator.getGamepads()`. | **DONE** |

### Block 4 — Local Privacy, Forensics & Background Persistence

| # | Critique | Threat / Architectural Flaw | Planned / Implemented Fix | Status |
| --- | --- | --- | --- | --- |
| **16** | **Plaintext On-Disk Profile Artifacts** | `History`, `Favicons`, `Visited Links`, `TransportSecurity`, `Network Persistent State`, `HTTP Cache`, `IndexedDB`, `LocalStorage`, `GPUCache` remain unencrypted on disk. | Ephemeral RAM-only engine mode (`privacy.ephemeral_engine_cache`, disabling disk/media/GPU shader caches via `--disable-gpu-shader-disk-cache` & `--disk-cache-size=1` and keeping Chromium `PbBrowserContext` off-the-record while retaining bookmarks/prefs/AEAD vault), plus `pb::storage::secure_wipe_tree()` purging leftover `<profile_dir>/engine` plaintext artifacts on start/exit. | **DONE** |
| **17** | **SQLite Freelist/WAL & LevelDB Forensic Recovery** | Deleted history/cookies remain recoverable in SQLite unallocated pages (`-wal`/`-shm`) and LevelDB `.sst` tombstones. | `0120-pb-sqlite-secure-delete-and-forensics.patch` enforcing `PRAGMA secure_delete=ON`, `PRAGMA temp_store=MEMORY`, and `SQLITE_CHECKPOINT_TRUNCATE` WAL truncation on every clean `sql::Database` close (`privacy.sqlite.secure_delete`), plus `pb::storage::secure_wipe_file()` zero-overwriting `history.json` on clear/close. | **DONE** |
| **18** | **Service Workers & Background Persistence** | Service Workers execute and cache state after tab close and are a frequent source of Chromium UAF CVEs. | `0121-pb-disable-service-workers-bg-sync.patch` demoting `BackgroundFetch`, `PeriodicBackgroundSync`, `PushMessaging`, and `PushMessageDataBytes` off `"stable"` in Blink and rejecting `ServiceWorkerContainer.register()` by default unless `--pb-allow-service-workers` is enabled via `dom.serviceWorkers.enabled` in `about:config`. | **DONE** |

### Block 5 — Engine Security, Sandboxing & Resource Control

| # | Critique | Threat / Architectural Flaw | Planned / Implemented Fix | Status |
| --- | --- | --- | --- | --- |
| **19** | **Per-Site JIT / WASM / WebGL Controls** | Global `hardened-no-jit` removes JIT completely, but everyday profiles (`trimmed`/`full`) benefit from default-jitless with per-domain JIT/WASM/WebGL opt-in (Vanadium / Edge SDSM model). | Per-origin `v8_optimize` / WASM / WebGL policy overrides in `PbContentBrowserClient` and `about:preferences`. | **TODO** |
| **20** | **Allocator Hardening, CFI & ARM64 PAC/BTI** | Disabling `use_partition_alloc_as_malloc` for `dlopen()` drops MiraclePtr (BRP); `is_cfi = false` and `arm_control_flow_integrity = "none"` trade exploit mitigation for CI build speed. | Integrate `hardened_malloc` option for host binaries, enable CFI release profile, and build PAC/BTI-enabled Rust stdlib for Android ARM64. | **TODO** |
| **21** | **Android Multi-Process Sandbox (`ChildProcessService`)** | `pb_content` on Android currently defaults to `--single-process` pending `isolatedProcess=true` Java/NDK service binding. | Wire minimal pure-FOSS `ChildProcessService` (`android:isolatedProcess="true"`) into our zero-Gradle Android APK builder. | **TODO** |
| **22** | **RAM/CPU Bloat & Built-In Matrix Firewall** | Chromium spawns heavy background processes and lacks a native uMatrix-grade `1st/3rd-party × resource-type` matrix firewall in `//net`. | Built-in `pb_net_guard` matrix firewall (`script`, `xhr`, `frame`, `websocket`, `font`, `media`, `image`, `wasm`) + aggressive background tab discarding/freezing. | **TODO** |
