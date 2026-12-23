# Third-Party Notices

Original source code in Progressive Browser is licensed under the GNU Affero
General Public License, version 3 only (`AGPL-3.0-only`). See [`LICENSE`](LICENSE).

## Mozilla Firefox UI Icons and Theme Tokens (`MPL-2.0`)

Icon vector path geometry in `src/ui/icons.cc` and Firefox era design tokens
(colors, spacing, corner radii, and control dimensions for Proton, Nova,
Photon, and Australis) in `src/ui/tokens.cc` are derived from Mozilla Firefox
under the **Mozilla Public License, Version 2.0 (`MPL-2.0`)**, which is
compatible with `AGPL-3.0-only` under MPL-2.0 Section 3.3.

- **Upstream repository:** https://github.com/mozilla-firefox/firefox
- **Pinned revision:** `ea99c8e596d9ea298bab30943a18d7a01238ab69`
- **License text:** https://mozilla.org/MPL/2.0/

Sourced icon paths (Proton & Nova layers):
- `browser/themes/shared/icons/back.svg`
- `browser/themes/shared/icons/forward.svg`
- `browser/themes/shared/icons/bookmark.svg`
- `browser/themes/shared/icons/bookmark-hollow.svg`
- `browser/themes/shared/icons/bookmarks-toolbar.svg`
- `browser/themes/shared/icons/history.svg`
- `browser/themes/shared/icons/pin.svg`
- `browser/themes/shared/icons/tab.svg`
- `browser/themes/shared/icons/menu.svg`
- `browser/themes/shared/icons/plus-12.svg`
- `browser/themes/shared/icons/minus-12.svg`
- `browser/themes/shared/icons/sidebar-collapsed.svg`
- `browser/themes/shared/icons/sidebar-expanded.svg`
- `browser/themes/shared/downloads/downloads.svg`
- `browser/themes/shared/controlcenter/tracking-protection.svg`
- `toolkit/themes/shared/icons/reload.svg`
- `toolkit/themes/shared/icons/close.svg`
- `toolkit/themes/shared/icons/security.svg`
- `toolkit/themes/shared/icons/search-glass.svg`
- `toolkit/themes/shared/icons/defaultFavicon.svg`
- `toolkit/themes/shared/icons/settings.svg`
- `toolkit/themes/shared/icons/arrow-up.svg`
- `toolkit/themes/shared/icons/arrow-down.svg`
- `toolkit/themes/shared/icons/arrow-left.svg`
- `toolkit/themes/shared/icons/arrow-right.svg`
- `toolkit/themes/shared/icons/more.svg`

## Libraries Fetched via `cmake-everywhere`

Build-time dependencies declared in `CMakeLists.txt` (`splice`, `skiff`,
`skiff-widgets`, `skiff-framework`, `SDL3`, `Skia`, and transitive ports)
retain their respective open-source licenses.
