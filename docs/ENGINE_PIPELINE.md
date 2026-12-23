# Stage 1b — Custom Ungoogled & Hardened Engine Pipeline

Progressive Browser isolates its C++26/Skia Firefox GUI shell (`pb.ui` / `pb.core`)
behind a narrow pure-C ABI ([`src/engine/pb_engine_capi.h`](../src/engine/pb_engine_capi.h)).

Stage 1a uses prebuilt Linux CEF 150 binaries so GUI work iterates in minutes.
**Stage 1b replaces those third-party prebuilts with our own reproducible,
ungoogled, privacy-hardened Chromium engine built entirely on free GitHub
Actions runners (`ubuntu-24.04` and `ubuntu-24.04-arm`).**

## Two-Step Architecture Behind `pb_engine_capi.h`

```
  pb.ui (C++26 modules, libc++, skiff, Skia, SDL3)
        |
        v  pure C11 ABI (src/engine/pb_engine_capi.h)
  +----------------------------------------------------------+
  | Stage 1a       | Spotify CEF 150 OSR (fast GUI baseline) |
  | Stage 1b-alpha | Ungoogled-CEF (Chromium + u-c + CEF)    |  <-- drop-in swap
  | Stage 1b-beta  | Direct //content/public libpb_engine.so |  <-- zero CEF layer
  +----------------------------------------------------------+
```

### Phase 1b-alpha: Ungoogled-CEF (Drop-In Replacement)
- Aligns pinned **Chromium 158 (`158.0.8127.108`)**, **`ungoogled-chromium`
  (`158.0.8127.107-1`)**, and **CEF branch `8127`**.
- Runs `ungoogled-chromium` binary pruning, domain substitution (`*.qjz9zk`),
  and filtered privacy patches (`exclude_uc_patches.txt` drops unused Chromium
  Views UI patches), followed by filtered CEF Alloy/OSR patches
  (`exclude_cef_patches.txt`) and Progressive Browser's verified series in
  `engine/ungoogled/patches/series`:
  - `0001-cef-compat-gcm-register.patch` — CEF `GCM_DISABLED` compatibility
  - `0002-cef-compat-disable-gaia-list-accounts.patch` — unconditional Gaia polling suppression
  - `0101-pb-disable-hyperlink-auditing.patch` — disables `<a ping>` in Blink
  - `0102-pb-disable-legacy-client-hints.patch` — disables legacy fingerprinting Client Hints (`dpr`, `device-memory`, `width`, `viewport-width`)
  - `0103-pb-disable-beacon-api-by-default.patch` — default-denies `navigator.sendBeacon()` unless `--pb-allow-beacon` is passed
- Produces a self-contained `pb-engine-ungoogled-<ver>-linux-<arch>.tar.xz`
  tarball exposing the exact `Release/libcef.so` + `Resources/` layout expected
  by `.github/actions/cef-setup/action.yml` and `desktop.yml`.

### Phase 1b-beta: Direct `//content` Engine (`libpb_engine.so`)
Once the chunked CI pipeline and patch maintenance loop are proven on 1b-alpha,
we eliminate the CEF abstraction layer and compile a minimal `libpb_engine.so`
directly against Chromium's `//content/public` and `//components/`:
- Zero patch conflicts between CEF and `ungoogled-chromium` / Cromite.
- Direct C++ control over `BrowserContext`, `NetworkContext`, `URLLoaderFactory`,
  `PermissionController`, Client Hints, WebRTC ICE policy, and Stage 2
  per-container storage/network isolation.
- Smaller binary footprint (no CEF views/chrome-style wrapper bloat).

## Free GitHub Actions Runner Engineering Budget

Standard public GitHub Actions runners (`ubuntu-24.04` x86_64 and
`ubuntu-24.04-arm`) provide **4 vCPU**, **16 GB RAM**, ~72 GB SSD (with ~25 GB
initially free), and a **6-hour per-job timeout**. Compiling Chromium cleanly
within these hard limits requires five deliberate constraints:

| Resource | Hard Limit | Mitigation in `engine-ungoogled.yml` |
| --- | --- | --- |
| **Disk space** | ~25 GB free default | Purge preinstalled SDKs (Android, .NET, CodeQL, Haskell, Swift, Docker cache) -> ~60 GB free; use Chromium `-lite` tarball (no layout tests/history); delete tarballs immediately after extraction |
| **RAM (compile & link)** | 16 GB | Provision **14 GB swapfile**; throttle `ninja -j3`; disable debug symbols (`symbol_level = 0`, `blink_symbol_level = 0`, `v8_symbol_level = 0`); disable ThinLTO (`use_thin_lto = false`) so `lld` fits comfortably under 12 GB |
| **Job timeout** | 6 hours (360 min) | **Chained multi-part jobs** (`prep` -> `build_01`..`build_08` -> `package`). Each chunk runs `ninja` under `timeout --signal=INT 16800` (4h 40m), checkpoints `out/Release` into a zstd artifact (`overwrite: true`), and exits early with `status=completed` as soon as `libcef.so` finishes linking |
| **Artifact size** | 10 GB per artifact | Compress `out/Release` with `zstd -T0 -3` after stripping unreferenced temp files; only retain build cache for `retention-days: 1` |
| **Privacy verification** | Zero silent Google endpoints | Automated `audit_domains.sh` checks both the patched source tree and final `libcef.so` + `.pak` files for residual Google telemetry/update/SafeBrowsing/sync hostnames before packaging |

## Hardened GN Baseline (`engine/ungoogled/args.gn`)

Key privacy and build-hygiene flags enforced at compile time:
- **Zero Google services:** `google_api_key = ""`, `google_default_client_id = ""`,
  `google_default_client_secret = ""`, `use_official_google_api_keys = false`,
  `safe_browsing_mode = 0`, `enable_reporting = false`, `enable_mdns = false`,
  `enable_media_remoting = false`, `enable_service_discovery = false`,
  `enable_remoting = false`, `enable_reading_list = false`, `enable_vr = false`.
- **Zero proprietary DRM/blobs:** `enable_widevine = false`,
  `bundle_widevine_cdm = false`, `enable_nacl = false`,
  `proprietary_codecs = false` (pure FOSS baseline; optional toggle documented).
- **CI memory & disk safety:** `is_debug = false`, `is_official_build = false`,
  `is_component_build = false`, `dcheck_always_on = false`, `symbol_level = 0`,
  `blink_symbol_level = 0`, `v8_symbol_level = 0`, `use_thin_lto = false`,
  `chrome_pgo_phase = 0`, `enable_precompiled_headers = false`.

## Running the Pipeline

Workflow: [`.github/workflows/engine-ungoogled.yml`](../.github/workflows/engine-ungoogled.yml) (`workflow_dispatch`):

1. **`mode: patch-audit` (fast ~2 min check):**
   - Downloads pinned `ungoogled-chromium` (`158.0.8127.107-1`) and CEF branch
     `8127` patch metadata.
   - Validates `engine/ungoogled/args.gn`, `versions.env`, and all shell scripts.
   - Computes the exact file-level overlap matrix between `ungoogled-chromium`
     patches and CEF patches, publishing the conflict report to the GitHub
     Actions Job Summary so conflict-resolution patches in
     `engine/ungoogled/patches/` can be authored deterministically before
     spending runner hours on a full compile.
2. **`mode: full-build`:**
   - Runs the full chained build (`prep` -> `build_01..08` -> `audit` ->
     `package`) for the selected architecture (`x86_64` or `arm64`) and outputs
     a drop-in engine tarball + `SHA256SUMS`.

## Switching `desktop.yml` to the Custom Engine

`.github/actions/cef-setup/action.yml` already supports custom engine overrides
via environment / repository variables:
- `PB_ENGINE_TARBALL_URL` — direct HTTPS URL to our packaged
  `pb-engine-ungoogled-*-linux-<arch>.tar.xz` release asset
- `PB_ENGINE_SHA256` — pinned SHA-256 checksum of that asset

When set, `desktop.yml` and `shoot.yml` seamlessly link and package our custom
ungoogled engine without changing a single line of CMake or C++26 code.
