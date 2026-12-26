# Stage 1b — FSDG / GNU Guix-Grade Ungoogled Engine Pipeline

Progressive Browser isolates its C++26/Skia Firefox GUI shell (`pb.ui` / `pb.core`)
behind a narrow pure-C ABI ([`src/engine/pb_engine_capi.h`](../src/engine/pb_engine_capi.h)).

Stage 1a uses prebuilt Linux CEF binaries so GUI iteration takes minutes.
**Stage 1b replaces those third-party prebuilts with our own FSDG-audited,
GNU Guix-parity, ungoogled Chromium engine built with pure FOSS system
toolchains (zero `depot_tools`, zero Google sysroots, zero opaque binary blobs).**

## Two-Step Architecture Behind `pb_engine_capi.h`

```
  pb.ui (C++26 modules, libc++, skiff, Skia, SDL3)
        |
        v  pure C11 ABI (src/engine/pb_engine_capi.h)
  +----------------------------------------------------------------+
  | Stage 1a       | Stock CEF OSR (fast GUI baseline)             |
  | Stage 1b-alpha | FSDG Ungoogled-CEF (Chromium + u-c + CEF)     | <-- drop-in swap
  | Stage 1b-beta  | Direct //content + //extensions (MV2) engine  | <-- zero CEF layer
  +----------------------------------------------------------------+
```

## FSDG & GNU Guix Parity Guarantees

Our engine preparation and CI pipeline is explicitly engineered to match or
exceed **GNU Guix's `ungoogled-chromium`** FSF Free System Distribution
Guidelines (FSDG) standards:

| Guarantee | Implementation in `engine/ungoogled/` | Verification Gate |
| --- | --- | --- |
| **1. Zero Google binary toolchains & sysroots** | `depot_tools` completely removed; `use_sysroot = false`, `use_custom_libcxx = true` (hardened in-tree LLVM `libc++` compiled from FOSS source, required by V8 Sandbox), `custom_toolchain = "//build/toolchain/linux/unbundle:default"`, `clang_use_chrome_plugins = false`, `use_mold = false`, `use_typescript_go = false`; compiled strictly with upstream FOSS LLVM/Clang 23 + `lld-23`, Rust Foundation `nightly-2026-10-16`, source-built pinned FOSS `gn` (`93808782`), source-built pinned FOSS Apache-2.0 Crubit `cc_bindings_from_rs` (`d757594f`), `ninja`, `node`, `bindgen` + `rustfmt` | `audit_fsdg_sources.py` rejects any workflow referencing `depot_tools` / `install-sysroot.py` and enforces 35 `args.gn` invariants |
| **2. Cryptographic source pinning** | Exact 64-hex `SHA-256` for `chromium-158.0.8127.108-lite.tar.xz` plus exact 40-hex commit SHAs for `ungoogled-chromium`, `cef`, `crubit`, and `gn` in [`versions.env`](../engine/ungoogled/versions.env) | `prep.sh` & `install_foss_deps.sh` verify upstream `.hashes` SHA-256 and `git rev-parse HEAD` before any patch, build, or unpack step |
| **3. System library unbundling** | 15 system libraries in [`system_libs.txt`](../engine/ungoogled/system_libs.txt) (`brotli`, `dav1d`, `flac`, `fontconfig`, `freetype`, `harfbuzz`, `libdrm`, `libjpeg`, `libpng`, `libwebp`, `libxml`, `libxslt`, `opus`, `zlib`, `zstd`) switched via Chromium's `build/linux/unbundle/replace_gn_files.py`, with bundled C/C++ implementation sources physically deleted | `prep.sh` validates every entry against Chromium 158's `replace_gn_files.py`; `audit_domains.sh --check-elf-unbundle` verifies `DT_NEEDED` ELF linkage post-build |
| **4. FSDG source & blob pruning** | [`fsdg_denied_paths.txt`](../engine/ungoogled/fsdg_denied_paths.txt) + [`prune_fsdg.py`](../engine/ungoogled/scripts/prune_fsdg.py) purge GNU Guix's `%denied-files` (`third_party/blink/perf_tests` incl. non-free `HarveyRayner.svg`, `esbuild`, `oak/mcp`, `tflite` models), Widevine CDM stubs, `third_party/unrar`, Google `llvm-build`/`rust-toolchain`/`node`/`sysroot`/`pgo_profiles`, and any stray ELF/PE/WASM/JAR blobs | [`audit_fsdg_sources.py`](../engine/ungoogled/scripts/audit_fsdg_sources.py) scans both extensions and magic bytes (`\x7fELF`, `MZ`, `\x00asm`, `\xca\xfe\xba\xbe`) pre-build and runs a negative+positive `--self-test` on every `patch-audit` CI run |
| **5. Zero DRM / CDM / Google endpoints / Web Store** | `enable_widevine = false`, `bundle_widevine_cdm = false`, `enable_library_cdms = false`, `enable_cdm_host_verification = false`, `enable_cdm_storage_id = false`, `safe_browsing_mode = 0`, `safe_browsing_use_unrar = false`, `proprietary_codecs = false`, `webnn_use_tflite = false`, `webnn_use_litert = false` | [`audit_domains.sh`](../engine/ungoogled/scripts/audit_domains.sh) (`PB_AUDIT_STRICT=1`) fails the build on any residual Google, Chrome Web Store, Widevine, or analytics domain |
| **6. Declarative GNU Guix definition** | [`contrib/guix/progressive-browser.scm`](../contrib/guix/progressive-browser.scm) provides a reproducible GNU Guix package & `guix shell -D` environment using pure FOSS inputs | Ready for FSDG distributions (GNU Guix, Parabola, Trisquel) |
| **7. OS autonomy & portable profiles (Firefox parity)** | Zero external keyring probing (`0104-pb-disable-os-keyring.patch` disables KWallet, GNOME Keyring, and XDG Secret Portal); profile-local isolated NSS cert DB (`0105-pb-profile-local-nssdb-and-key.patch` honors `PB_PROFILE_NSS_DIR` & `NSS_NoDB_Init` in ephemeral mode — never touches host `~/.pki/nssdb`); autonomous local Primary Password vault (`vault.pbenc`, PBKDF2-HMAC-SHA256 310k + ChaCha20-Poly1305 AEAD, feeding a 256-bit AES-256-GCM key to `PosixKeyProvider`); `use_mpris = false`, `use_gio = false`, `use_bluez = false`, `use_kerberos = false` | Live hunk verification + RFC crypto self-test + 34 GN invariants in `audit_fsdg_sources.py` |
| **8. Cromite-grade anti-fingerprinting** | Deterministic per-session Canvas 2D readback noise (`0106`: `getImageData`, `toDataURL`, `toBlob`, `OffscreenCanvas`), WebGL `UNMASKED_VENDOR`/`UNMASKED_RENDERER` masking (`0107`), WebAudio `AudioBuffer` noise (`0107`), `navigator.hardwareConcurrency` (4) & `deviceMemory` (8 GB) caps (`0107`), optional `TZ=UTC` spoofing — controllable in `about:preferences -> Privacy & Security` & `about:config` | Live hunk verification (`--fuzz=0`, 0 conflicts against Chromium 158) |

## Progressive Browser Patch Series (`engine/ungoogled/patches/series`)

Applied cleanly on top of pinned Chromium `158.0.8127.108` + `ungoogled-chromium`
`158.0.8127.107-1` + CEF branch `8127` (0 hunk conflicts, live-verified in CI):
- `0001-cef-compat-gcm-register.patch` — CEF `GCM_DISABLED` compatibility
- `0002-cef-compat-disable-gaia-list-accounts.patch` — unconditional Gaia polling suppression
- `0003-pb-system-unbundle-compat.patch` — Chromium 158 system-unbundle compatibility (`minizip`, `iamf_tools`/`devtools` `opus`, `libpng_for_testonly`, `run_cxxbridge.py` empty `--cfg`, `chrome/browser/background` stubs for `enable_background_contents=false`)
- `0004-pb-use-js-typescript.patch` — pure-JS TypeScript compiler fallback via system Node.js (eliminates prebuilt `tsgo` binary)
- `0005-pb-android-locales-compat.patch` — restores the `is_android` `_non_android_locales` (`"cy"`) subtraction in `build/config/locales.gni` after `ungoogled-chromium`'s `enable-extra-locales.patch`, keeping extended desktop locales intact while fixing `//components/strings/BUILD.gn` on Android
- `0006-pb-android-native-only-write-build-config.patch` — introduces `pb_android_native_only` (`default = false`; enabled on `android-content`) so `gn gen --root-target="//pb_content" --root-pattern="//pb_content:*"` can prune unreachable Java/JUnit/Chrome `BUILD.gn` files cleanly without false generated-input errors in `write_build_config()`
- `0101-pb-disable-hyperlink-auditing.patch` — disables `<a ping>` in Blink
- `0102-pb-disable-legacy-client-hints.patch` — disables legacy fingerprinting Client Hints (`dpr`, `device-memory`, `width`, `viewport-width`)
- `0103-pb-disable-beacon-api-by-default.patch` — default-denies `navigator.sendBeacon()` unless `--pb-allow-beacon` is passed
- `0104-pb-disable-os-keyring.patch` — disables Linux KWallet, GNOME Keyring (`org.freedesktop.secrets`), and XDG Secret Portal D-Bus probing by default so profiles remain self-contained and portable across desktop environments
- `0105-pb-profile-local-nssdb-and-key.patch` — pins `crypto::GetDefaultNSSConfigDirectory()` to `PB_PROFILE_NSS_DIR` (or `NSS_NoDB_Init` when `"none"`, ignoring host `~/.pki/nssdb`) and enables 256-bit AES-256-GCM per-profile key ingestion from the local Primary Password vault (`PB_PROFILE_KEY_FILE`, unlinked immediately after read) in `PosixKeyProvider`
- `0106-pb-fingerprint-canvas-noise.patch` — Cromite-grade deterministic per-session Canvas 2D readback noise across `getImageData()`, `toDataURL()`, `toBlob()`, and `OffscreenCanvas.convertToBlob()` (enabled by default; opt out via `--pb-disable-canvas-noise`)
- `0107-pb-fingerprint-webgl-audio-hardware.patch` — Cromite-grade WebGL `UNMASKED_VENDOR`/`UNMASKED_RENDERER` masking (`Generic` / `Generic Renderer`), WebAudio `AudioBuffer` `±1e-7` noise injection, and `navigator.hardwareConcurrency` (4) / `deviceMemory` (8 GB) caps (opt out via `--pb-disable-webgl-mask`, `--pb-disable-audio-noise`, `--pb-disable-hw-cap`)

## Free GitHub Actions Runner Engineering Budget

Standard public GitHub Actions runners (`ubuntu-24.04` x86_64 and
`ubuntu-24.04-arm`) provide **4 vCPU**, **16 GB RAM**, ~72 GB SSD, and a
**6-hour per-job timeout**:

| Resource | Hard Limit | Mitigation in `engine-ungoogled.yml` |
| --- | --- | --- |
| **Disk space** | ~25 GB free default | Purge preinstalled SDKs -> ~60 GB free; use Chromium `-lite` tarball; delete tarball & prep caches immediately; split artifacts into immutable `stage1b-src` (uploaded once) + incremental `stage1b-out` (`1.8 GB` split parts) |
| **RAM (compile & link)** | 16 GB | Provision **8 GB swapfile** (24 GB combined); throttle `ninja -j3`; disable debug symbols (`symbol_level = 0`, `blink_symbol_level = 0`, `v8_symbol_level = 0`); disable ThinLTO (`use_thin_lto = false`) |
| **Job timeout** | 6 hours (360 min) | **Chained multi-part jobs** (`prep_full` -> `build_01..04` -> `audit_and_package`), checkpointing only `out/Release` via `zstd -5` between chunks |
| **FSDG & privacy gate** | Zero blobs & zero Google endpoints | Pre-build `audit_fsdg_sources.py` + post-build `PB_AUDIT_STRICT=1 audit_domains.sh --check-elf-unbundle` |

## Modular Chromium Supply Profiles (`full`, `trimmed`, `hardened-no-jit`, `hardened-cfi`) & Direct `//content/`

Progressive Browser can ship Chromium in **four FSDG-audited profiles** across
**Desktop Linux** (`linux-cef`, `linux-content`) and **Android** (`android-content`),
plus our pure-C11 Zero-JS engine (`pb-nojs`, 7.7 MB APK / 7.3 MB Linux tarball):

| Profile | GN Overlay | Highlights |
| --- | --- | --- |
| **`full`** | [`engine/ungoogled/profiles/full.gn`](../engine/ungoogled/profiles/full.gn) | Full ungoogled/Cromite Blink + V8 JIT/WASM + WebRTC (non-proxied UDP guard) + PDFium + Print Preview + WebGL/WebGPU |
| **`trimmed`** | [`engine/ungoogled/profiles/trimmed.gn`](../engine/ungoogled/profiles/trimmed.gn) | Lean Blink + V8 + Net/TLS (`optimize_for_size = true`); strips PDFium, printing, CUPS, Dawn/WebGPU, SwiftShader, VA-API, PipeWire/PulseAudio, spellcheck, compose, plugins, and Chromium extensions (~45–60% smaller) |
| **`hardened-no-jit`** | [`engine/ungoogled/profiles/hardened-no-jit.gn`](../engine/ungoogled/profiles/hardened-no-jit.gn) | All `trimmed` cuts plus `v8_enable_lite_mode = true`, `v8_enable_webassembly = false`, `v8_enable_turbofan = false`, `v8_enable_maglev = false` (zero RWX JIT pages; `--js-flags=--jitless --no-expose-wasm`) |
| **`hardened-cfi`** | [`engine/ungoogled/profiles/hardened-cfi.gn`](../engine/ungoogled/profiles/hardened-cfi.gn) | Maximum exploit mitigation for >= 32 GB builders: all `hardened-no-jit` cuts + `is_cfi = true`, `use_cfi_icall = true`, `use_cfi_cast = true`, `use_thin_lto = true`, `enable_gwp_asan = true` (host desktop shell also supports `-DPB_HARDENED_MALLOC=ON` & `-DPB_ENABLE_CFI=ON`) |

Direct `//content/` embedding ([`engine/ungoogled/pb_content/`](../engine/ungoogled/pb_content/))
builds `libpb_content.so` directly on `//content/public` with zero `//chrome` or
`//cef` coupling, implementing [`src/engine/pb_engine_capi.h`](../src/engine/pb_engine_capi.h)
and loaded cleanly by [`src/engine/content_capi.c`](../src/engine/content_capi.c)
(`-DPB_ENGINE=content -DPB_CHROMIUM_PROFILE=full|trimmed|hardened-no-jit|hardened-cfi -DPB_CONTENT_ROOT=...`)
on both Desktop Linux and Android APKs. On Android `PB_ENGINE=content`, CMake
automatically selects [`android/AndroidManifest-content.xml`](../android/AndroidManifest-content.xml)
with four `android:isolatedProcess="true"` sandboxed renderer services backed by
[`PbChildProcessService.java`](../android/java/org/progressivesoftware/browser/PbChildProcessService.java).
For ARM64 PAC/BTI release builds, recompile Rust `core`/`alloc`/`std` from
source with `RUSTFLAGS="-Zbranch-protection=pac-ret,bti"` (`cargo -Z build-std`)
and set `arm_control_flow_integrity = "standard"`.

All 12 `(target × profile)` combinations are composed and FSDG-verified by
[`engine/ungoogled/scripts/compose_args.py`](../engine/ungoogled/scripts/compose_args.py)
on every `engine-ungoogled.yml` `patch-audit` run.

### Pure-FOSS Android Cross-Compilation (`android-content`)

For `target = android-content` (`arm64`),
[`engine/ungoogled/scripts/setup_foss_android_ndk.sh`](../engine/ungoogled/scripts/setup_foss_android_ndk.sh)
populates Chromium 158's expected `third_party/android_toolchain/ndk` and
`third_party/android_sdk/public` paths **strictly after** `audit_fsdg_sources.py`
passes with 0 blobs, using only pure-FOSS components (zero Google binary NDK/SDK):
- Source-built AOSP Bionic sysroot + `compiler-rt` Android builtins from `j4niwzis/minimal-android-ndk.cpp` (augmented cleanly from AOSP source headers with API 35/36 media/buffer/keycode enums, Linux 6.8 `UFFDIO_MOVE` UAPI, and in-tree ICU/Vulkan headers)
- Upstream FOSS LLVM/Clang 23 + `lld-23` and Rust Foundation `aarch64-linux-android` stdlib
- Distro FOSS OpenJDK 17 (`javap`), `aapt2`, `aidl`, `zipalign`, `dexdump`, `protoc`, and AOSP `android-sdk-platform-23` (`android.jar` augmented with source-compiled AOSP `Process.isIsolated()` and `SurfaceControl` stubs)

#### Verified Real Chromium `158.0.8127.108` CI Results

- **`gn-check` + C++23 object smoke tests**:
  - **`linux-content` (`trimmed`, `x64`)**: 11,630 GN targets, 35,112 Ninja steps, 0 blobs, `x86-64` C++23 `cycleclock.o` PASS
  - **`linux-content` (`hardened-no-jit`, `x64`)**: 11,630 GN targets, 35,001 Ninja steps, 0 blobs, `x86-64` C++23 `cycleclock.o` PASS
  - **`android-content` (`trimmed`, `arm64`)**: 13,249 GN targets (2.89 s), 40,128 Ninja steps, 0 blobs, `ARM aarch64` C++23 `cycleclock.o` PASS
  - **`android-content` (`hardened-no-jit`, `arm64`)**: 13,249 GN targets (2.56 s), 39,751 Ninja steps, 0 blobs, `ARM aarch64` C++23 `cycleclock.o` PASS
- **Complete `full-build` + FSDG binary audit — Desktop Linux `linux-content` (`trimmed`, `x86_64`, Zero-CEF)**:
  - Compiled & linked all 35,112+ Ninja steps end-to-end on pure FOSS toolchains (`engine-ungoogled.yml` run `51995381292`, packaged artifact `pb-engine-linux-content-trimmed-fsdg-x86_64`, **53.54 MiB** / `56,142,251` bytes `.tar.xz`).
  - Stripped `libpb_content.so` (**182 MiB** raw x86-64 ELF) + `icudtl.dat` (11 MiB) + `v8_context_snapshot.bin` (694 KiB) + `snapshot_blob.bin` (349 KiB) + `pb_content.pak` (297 KiB), exporting all 55 canonical `pb_engine_*` C-ABI symbols with live `BrowserMainRunner`, `PbContentClient`, `aura::ScreenOzone` + per-tab `aura::WindowTreeHost`, and full input/zoom/find/cookie-clear forwarding.
  - Strict post-build audit (`PB_AUDIT_STRICT=1 audit_domains.sh --check-elf-unbundle`): **0 forbidden domain hits**, and all **14/14 unbundled FOSS system libraries** dynamically linked in `DT_NEEDED` (`libz`, `libminizip`, `libjpeg`, `libwebp`, `libfreetype`, `libfontconfig`, `libharfbuzz`, `libxml2`, `libxslt`, `libopus`, `libFLAC`, `libdav1d`, `libbrotlidec`, `libzstd`; Chromium 158 uses memory-safe Rust Skia PNG codecs).
  - Packaged into a complete Zero-CEF Linux `progressive-browser` tarball (`desktop.yml` run `52009875867`, **82.75 MiB** / `86,765,519` bytes — **4.1× smaller than the 341 MiB stock CEF Linux tarball**, 0 `libcef` linkage) and live-booted under Xvfb (`http://127.0.0.1:18080/` returned `GET / HTTP/1.1 200`, Blink parsed `<title>PB Zero-CEF Live Test</title>` and delivered it live into the Firefox Proton tab bar; `use_partition_alloc_as_malloc = false` + `enable_backup_ref_ptr_support = false` subsequently added to `linux-content.gn` & `android-content.gn` to prevent `IsManagedByPartitionAlloc()` crashes when `dlopen()`ing `libpb_content.so` into glibc/Bionic hosts).
- **Complete `full-build` + FSDG binary audits — Android `android-content` (`arm64`, API 28)**:
  - **`hardened-no-jit` (zero-JIT / zero-WASM + live `BrowserMainRunner` + `pb_content.pak`)**: `engine-ungoogled.yml` run `51927007387`, engine artifact `pb-engine-android-content-hardened-no-jit-fsdg-arm64` (**43.02 MiB** / `45,109,560` bytes `.tar.xz`), stripped `libpb_content.so` **148.44 MiB** (`155,650,496` B, 16 KB `PT_LOAD`), `icudtl.dat` (8.85 MiB), `pb_content.pak` (218 KiB), `snapshot_blob.bin` (70 KiB), **0 forbidden domain hits**.
  - **`trimmed` (full V8 TurboFan + Maglev + WebAssembly + live `BrowserMainRunner` + `pb_content.pak`)**: `engine-ungoogled.yml` run `51895271037`, engine artifact `pb-engine-android-content-trimmed-fsdg-arm64` (**45.99 MiB** / `48,224,801` bytes `.tar.xz`), stripped `libpb_content.so` **163.06 MiB** (`170,985,920` B, 16 KB `PT_LOAD`), `icudtl.dat` (8.85 MiB), `pb_content.pak` (218 KiB), `snapshot_blob.bin` (75 KiB), **0 forbidden domain hits**.

#### Measured Pure-FOSS Distribution Sizes (Desktop Linux `x86_64` & Android `arm64-v8a`)

**Desktop Linux (`x86_64`, `.tar.gz`):**

| Variant | Archive Size | Engine Backend | JS / WASM | FSDG / Unbundle Audit |
| --- | --- | --- | --- | --- |
| **`pb-nojs` (Zero-JS)** | **~7 MiB** | Pure-C11 `pb_nojs` | None (zero JS) | 100% FOSS |
| **`pb-content` (`trimmed`, Zero-CEF)** | **82.75 MiB** (`86,765,519` B) | Direct Chromium 158 `//content/` (`libpb_content.so`) | Full V8 JIT + WASM | **0 forbidden domains**, **14/14 unbundled system libs**, **4.1× smaller than CEF** |
| **Stock CEF (Stage 1a baseline)** | **341 MiB** | Prebuilt `libcef.so` | Full V8 JIT + WASM | Stage 1a GUI baseline |

**Pure-FOSS Android APKs (`arm64-v8a`, zero Gradle / zero Google NDK — `zipalign -c 4`, `apksigner verify --verbose`, `dexdump -c`, and 16 KB ELF + `DT_NEEDED` all passing):**

| Variant (`arm64-v8a`) | Stripped Test-Signed APK | Debug APK | `libpb_content.so` (raw → APK) | `libprogressive_browser.so` (raw → APK) | Runtime Assets (raw → APK) | Min SDK / Sig |
| --- | --- | --- | --- | --- | --- | --- |
| **`pb-nojs` (Zero-JS)** | **7.71 MiB** (`8,085,992` B) | 8.72 MiB (`9,142,760` B) | — | 21.70 MiB → 7.70 MiB | — | API 23 / v1+v2+v3 |
| **`pb-content` (`hardened-no-jit`)** | **70.45 MiB** (`73,871,925` B) | 71.25 MiB (`74,707,509` B) | 148.44 MiB → 61.94 MiB | 16.22 MiB → 5.25 MiB | `icudtl.dat` 8.85 MiB → 2.99 MiB + `pb_content.pak` 218 KiB → 199 KiB + `snapshot_blob.bin` 70 KiB → 67 KiB | API 28 / v3 |
| **`pb-content` (`trimmed`, full V8 JIT + WASM)** | **75.34 MiB** (`79,004,213` B) | 76.14 MiB (`79,839,797` B) | 163.06 MiB → 66.83 MiB | 16.22 MiB → 5.25 MiB | `icudtl.dat` 8.85 MiB → 2.99 MiB + `pb_content.pak` 218 KiB → 199 KiB + `snapshot_blob.bin` 75 KiB → 71 KiB | API 28 / v3 |

*(Adding full V8 TurboFan + Maglev JIT + WebAssembly on Android costs only **+4.89 MiB** in APK size over `hardened-no-jit`.)*

## Running the Pipeline

Workflow: [`.github/workflows/engine-ungoogled.yml`](../.github/workflows/engine-ungoogled.yml) (`workflow_dispatch`):

1. **`mode: patch-audit` (fast ~2 min check):**
   - Verifies SHA-256 of `chromium-158.0.8127.108-lite.tar.xz` against upstream `.hashes` and exact git commits for `ungoogled-chromium` and `cef`.
   - Validates `args.gn` against all 35 mandatory FSDG/Guix invariants, validates all 9 modular `(target × profile)` compositions, and verifies zero `depot_tools` usage.
   - Validates every library in `system_libs.txt` against Chromium 158's `replace_gn_files.py`.
   - Runs `audit_fsdg_sources.py --self-test` (synthetic blob injection -> catch -> `prune_fsdg.py` -> clean pass).
   - Verifies live hunk-level application of all overlapping `u-c` + `CEF` + Progressive Browser patches against upstream Chromium tag sources (0 conflicts required).
2. **`mode: gn-check` (~15 min):**
   - Runs full FSDG prep for the selected `(target, profile, arch)` and verifies `gn gen` + `ninja -n` graph generation for `libcef` or `pb_content` without running the multi-hour compile chunks.
3. **`mode: full-build`:**
   - Runs the complete FSDG build (`prep_full` -> `build_01..04` -> `audit_and_package`) with pure system toolchains and outputs `pb-engine-<target>-<profile>-fsdg-<ver>-<cpu>.tar.xz` + `.sha256`. Supports `resume_run_id` / `resume_src_run_id` for resuming interrupted multi-chunk runs from checkpoint artifacts.
4. **`mode: package-only`:**
   - Re-runs `audit_domains.sh` (`PB_AUDIT_STRICT=1`) and packages a previously completed `build_04` checkpoint (`resume_run_id`) without recompiling.

To package the built Android `libpb_content.so` directly into a pure-FOSS APK, dispatch
[`.github/workflows/android.yml`](../.github/workflows/android.yml) with
`engine=content`, `chromium_profile=hardened-no-jit|trimmed|full`, and `content_run_id=<engine-ungoogled-run-id>` (or `content_tarball_url`).

To build, package, and live-test a Zero-CEF Desktop Linux tarball directly against our FSDG `libpb_content.so`, dispatch
[`.github/workflows/desktop.yml`](../.github/workflows/desktop.yml) with
`build_linux_content=true`, `chromium_profile=trimmed|hardened-no-jit|full`, and `content_run_id=<engine-ungoogled-run-id>` (or `content_tarball_url`).

## Switching `desktop.yml` to the Custom FSDG Engine

`.github/actions/cef-setup/action.yml` already supports custom engine overrides
via environment / repository variables:
- `PB_ENGINE_TARBALL_URL` — direct HTTPS URL to our packaged `pb-engine-ungoogled-fsdg-*-linux-<arch>.tar.xz`
- `PB_ENGINE_SHA256` — pinned SHA-256 checksum of that asset

## Stage 2 Roadmap: Direct `//content` + FOSS Manifest V2 Extensions

Once Stage 1b-alpha proves the FSDG engine pipeline end-to-end, Stage 1b-beta /
Stage 2 eliminates CEF altogether and compiles a direct `libpb_engine.so` over
`//content/public` + `//extensions` with:
- Retained **Manifest V2 + `webRequestBlocking`** and Native Messaging (for FOSS extensions like uBlock Origin, KeePassXC-Browser, Bitwarden, Dark Reader, Violentmonkey, NoScript).
- Firefox compatibility shims (`browser.*`, `.xpi` loader, `contextualIdentities` over `StoragePartition`, `dns.resolve()`, `sidebar_action` mapped into our native `skiff` sidebar, `tabs.hide()`).
- Zero Chrome Web Store or proprietary extension store integration.
