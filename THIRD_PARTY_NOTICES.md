# Third-Party Notices

All source code in this repository (`src/`, `engine/ungoogled/`, `android/`,
`tools/`, `cmake/`, `tests/`) is original work licensed under the GNU Affero
General Public License, version 3 only (`AGPL-3.0-only`). See [`LICENSE`](LICENSE).

Zero MPL-2.0 or proprietary source files are embedded in this repository:
vector icon geometry (`src/ui/icons.cc`) and WCAG-verified era design tokens
(`src/ui/tokens.cc`) are clean-room `AGPL-3.0-only` implementations.

## Build-Time & Optional Engine Dependencies

External dependencies fetched at build time retain their respective free and
open-source licenses (all compatible with `AGPL-3.0-only` / GNU FSDG):

- **j4niwzis/mux stack (`skiff`, `skiff-widgets`, `skiff-framework`):** `AGPL-3.0-only`
- **`splice`:** `GPL-3.0-only`
- **`SDL3`:** `Zlib`
- **`Skia`:** `BSD-3-Clause`
- **`OpenSSL` (used by `PB_ENGINE=nojs` for TLS 1.3):** `Apache-2.0`
- **Direct Chromium `//content/` (`PB_ENGINE=content`, FSDG-audited):** `BSD-3-Clause` (wrapped by our `AGPL-3.0-only` `engine/ungoogled/pb_content/` bridge)
- **Optional Chromium Embedded Framework (`PB_ENGINE=cef`):** `BSD-3-Clause` (optional legacy desktop backend; superseded by our `AGPL-3.0-only` `pb_content` and `pb-nojs` backends)
