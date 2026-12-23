# Progressive Browser Engine Patches (Stage 1b)

This directory holds Progressive Browser's own patch series applied on top of
`ungoogled-chromium` and CEF during Stage 1b engine builds.

## Ordering (`series`)

1. **`00xx-cef-compat-*.patch`** — minimal conflict-resolution patches reconciling
   files touched by both `ungoogled-chromium` and `cef/patch/patches/`.
2. **`01xx-privacy-*.patch`** — Progressive Browser architectural privacy patches
   (accumulated in `docs/PRIVACY_CRITIQUE.md`, e.g., Default-Deny permission
   defaults, strict network partitioning, telemetry/ping removal).
3. **`02xx-osr-perf-*.patch`** — off-screen rendering & shared-surface
   optimizations for `pb.engine` (`skiff`/Skia compositing).

Run the `engine-ungoogled` GitHub Actions workflow in **`patch-audit`** mode
whenever bumping `engine/ungoogled/versions.env` to inspect the exact file
overlap between upstream `ungoogled-chromium` and CEF before launching a full
build.
