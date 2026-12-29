# Progressive Browser

A privacy-first deep fork and architectural re-engineering of Chromium
components, built for privacy enthusiasts and power users rather than the mass
market.

Chromium makes numerous architectural trade-offs in favor of mainstream
convenience at the expense of privacy, auditability, and user control.
Progressive Browser aims to systematically document and undo those trade-offs,
strip away non-essential Google and `chrome/` layers, improve performance and
architecture, and present a native Firefox-like interface rather than Chromium
chrome.

## Principles

- **Privacy over mainstream convenience.** Decisions that trade privacy for
  mass-market comfort — unsolicited background traffic, weakly isolated browser
  state, default-allow web capabilities, plaintext on-disk state — are treated
  as architectural bugs, not acceptable defaults.
- **Pure C++26 modules and `AGPL-3.0-only` wherever possible.** All original
  code (UI shell, engine bridge, configuration, privacy infrastructure, and
  build orchestration) is written in C++26 modules under `AGPL-3.0-only`, paired
  with strict FOSS hygiene for upstream Chromium components.
- **Built on the [`j4niwzis/mux`](https://github.com/j4niwzis/mux) stack.**
  Reuses C++26 modules, [`skiff`](https://github.com/j4niwzis/skiff),
  [`skiff-widgets`](https://github.com/j4niwzis/skiff-widgets),
  [`skiff-framework`](https://github.com/j4niwzis/skiff-framework) (Skia in an
  SDL3 window), [`cmake-everywhere`](https://github.com/j4niwzis/cmake-everywhere),
  [`knot`](https://github.com/j4niwzis/knot),
  [`alef`](https://github.com/j4niwzis/alef), and
  [`splice`](https://github.com/j4niwzis/splice).
- **Multi-era 1:1 Firefox-like native UI.** No Chromium Views/Aura on desktop
  and no Java browser chrome on Android — one native C++26 interface drawn with
  Skia over SDL3, supporting selectable Firefox UI eras (Proton, Photon,
  Australis, and more) over a single browser model. See
  [`docs/GUI.md`](docs/GUI.md).
- **Clean `shell <-> engine` boundary (`pb.engine`).** The UI shell talks to
  the Chromium engine across a narrow, explicit C ABI. Shell iteration stays
  fast and independent of Chromium rebuilds, and engine backends can be swapped
  or refactored without rewriting the UI.
- **Cross-platform and CI-first.** Linux Desktop first, Android next, followed
  by additional platforms. Everything is structured to build reproducibly in
  standard CI.

## Key Privacy & FOSS Capabilities

- **100% Clean-Room `AGPL-3.0-only` Source Tree:** Zero `MPL-2.0` or proprietary files across the entire repository — original vector iconography (`src/ui/icons.cc`) and WCAG 2.1 AA/AAA-verified theme tokens (`src/ui/tokens.cc`) across Nova, Proton, Photon, and Australis eras, continuously checked by `tests/test_agpl_wcag_audit.py`.
- **Native GNU LibreJS Gate (`src/engine/pb_librejs.h`):** Built-in Free JavaScript license verifier (`@license magnet:`, `SPDX-License-Identifier` with `AND`/`OR`, `@licstart`/`@licend`, trivial-script heuristic) with Off / Audit / Enforce modes and real streaming script-body verification across arbitrary domains.
- **Native ABP / uBlock Origin / Hosts Filter Engine (`src/engine/pb_filter_list.h`):** Zero-JS pure-C11 ad/tracker filter engine supporting hosts files, `||domain^`, `@@` exceptions, `$third-party`/`$first-party`, `$domain=`, and resource-type modifiers from `<profile>/filters/*.txt`, unified with a 368-domain FNV-1a hashed tracker core across all engines.
- **AEAD Encrypted Profile at Rest & Zero-Knowledge E2EE Backups (`src/storage.cc`):** Primary Password Vault (`vault.pbenc`, PBKDF2-HMAC-SHA256 310k + RFC 8439 ChaCha20-Poly1305, zero OS keyring) encrypts `bookmarks.json`, `history.json`, and `session.json` at rest with per-file AAD, plus one-click authenticated `pb-backup.pbenc` export/restore for Syncthing / Nextcloud / USB sync and standard Netscape/Firefox `bookmarks.html` export/import.
- **Per-Session Anti-Fingerprinting & New Identity (`Ctrl+Shift+U`):** Seeded per-origin deterministic Canvas/Audio/ClientRects noise, WebGL/hardware/timezone/PrivacyTests.org API defenses (`src/engine/pb_page_inject.h`), letterboxing, and one-click session burn + seed rotation.
- **Per-Site Shields, Live Audit Log & Built-In Dashboards:** One-click per-site JIT / WebGL / Matrix 3P / LibreJS overrides in the Shield popup, **`about:privacy`** (4 hardening presets, Live Privacy Hardening Audit Score 0–100% / Grade A+..D, Live Privacy Shield Log of recent blocked requests without DevTools, One-Click Tor SOCKS5h toggle, declarative `pb_policy.json` export/import, E2EE `.pbenc` backups, `bookmarks.html` I/O, and filter list reload), and **`about:certificate`** (live X.509 TLS protocol, cipher, Subject/Issuer, SHA-256 leaf fingerprint + TOFU pin-change detection across `CEF`, `//content/`, and `pb-nojs`).
- **Network Sovereignty & Interactive Zero-JS Mode (`pb-nojs`):** Defaults to no-log **Mullvad DNS** DoH (with Mullvad Base ad-blocking, Quad9, NextDNS, and Cloudflare options), live RFC 8484 DoH + SOCKS5h/Tor `.onion` tunneling + RFC 6265 First-Party-Isolated cookies + FOSS/Zero-JS search engines (`DuckDuckGo HTML`, `Mojeek`, `SearXNG`) + safe interactive GET `<form>` search (blocking POST downgrade & mixed-content forms) + Reader Mode (`Ctrl+Alt+R`) + `view-source:` (`Ctrl+U`).
- **Firefox WebExtensions (`PB-GeckoExt`) & CI Verification:** Native `.xpi` / MV2 + MV3 `browser.*` translation layer with MV3 `declarativeNetRequest` across both CEF and our pure-`AGPL-3.0-only` direct `//content/` engine, backed by 8 automated CI C11/Python test suites (`tests/`).

## Roadmap

Work proceeds in stages so there is always a working browser alongside
long-term architectural goals:

1. **Stage 1a — Firefox-like Native Shell (Linux Desktop).** Implement the
   C++26/`skiff`/SDL3 shell with a Firefox-like desktop UX behind `pb.engine`,
   initially backed by a prebuilt Chromium/CEF runtime so standard CI builds
   run in minutes.
2. **Stage 1b — Ungoogled Engine.** Replace the stock backend behind
   `pb.engine` with a dedicated ungoogled/hardened Chromium `content/` build
   (incorporating engine-level patches from `ungoogled-chromium` and `Cromite`
   while omitting the `chrome/` UI layer) produced by a separate CI pipeline.
3. **Stage 2 — Chromium Privacy Critique & Hardening.** Accumulate a structured
   catalog of privacy and architectural complaints against Chromium and resolve
   them in the engine and shell (first-class isolated containers with
   per-container network and proxy contexts, default-deny per-domain controls,
   zero-unsolicited-network guarantees, encrypted local storage and RAM-only
   sessions, anti-fingerprinting policies, content blocking / extensibility, and
   engine/V8 hardening).
4. **Stage 3 — Cross-Platform & Deeper Architecture.** Bring the native
   C++26/Skia shell to Android and additional platforms, further debloat
   Chromium components, and optimize performance and memory usage.

## Documentation

- [`docs/GUI.md`](docs/GUI.md) — Multi-era 1:1 Firefox GUI architecture
  (Proton, Nova, Photon, Australis), reference tokens, compositing, CI visual
  verification, and Stage 1a milestones.
- [`docs/ENGINE_PIPELINE.md`](docs/ENGINE_PIPELINE.md) — Stage 1b custom
  ungoogled & hardened Chromium engine CI pipeline (free GitHub Actions budget,
  chunked multi-part builds, patch compatibility audit, and domain auditing).
- [`docs/CHROMIUM_CRITIQUE.md`](docs/CHROMIUM_CRITIQUE.md) — Structured
  catalog of privacy, security, and architectural critiques against Chromium
  and their sequential resolution status in Progressive Browser.

## Repository Conventions

- **English only:** code, comments, commit messages, issues, and documentation.
- **Code style:** aligned with `j4niwzis/mux` (C++26 modules only, strongly
  typed boundaries, no string-based dispatch, declarative ranges, static
  composition in release builds).

## License

Original code in this repository is licensed under the GNU Affero General
Public License, version 3 only (`AGPL-3.0-only`) — see [`LICENSE`](LICENSE).

Upstream Chromium components remain under their respective permissive and
copyleft FOSS licenses (primarily BSD-3-Clause, MIT, Apache-2.0, MPL-2.0, and
LGPL). Proprietary binary blobs and incompatible third-party components are
excluded.
