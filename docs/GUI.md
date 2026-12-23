# GUI Specification — Multi-Era 1:1 Firefox Interface

Progressive Browser implements a **1:1 native C++26 recreation of Firefox's
desktop interface** on top of the `j4niwzis/mux` UI stack (`skiff`,
`skiff-widgets`, `skiff-framework`, Skia, SDL3), decoupled from the Chromium
engine behind the `pb.engine` C ABI.

Rather than locking users into a single browser chrome design (or relying on
fragile `userChrome.css` hacks), Progressive Browser treats **Firefox UI eras**
as first-class, statically composed UI skins sharing one browser model.

## Architecture

### 1. Single Model, Multiple Eras

Following `j4niwzis/mux`'s separation of model, requests, and views:

```
  pb.ui.era.{proton, photon, australis, ...}
        |   pure skiff.compose builders + era tokens + geometry
        v
  pb.ui.common    shared Chrome widgets (urlbar input, tab strip logic,
        |         menus, findbar, status panel, viewport node, icons)
        |    ^
  requests  model
        v    |
  pb.core         one typed browser model: windows, tabs, tab groups,
        |         containers, navigation, bookmarks, history, downloads,
        |         find state, sidebar state, popups, preferences
        v
  pb.engine       narrow C ABI bridge to Chromium (OSR texture frames,
                  input routing, navigation, lifecycle)
```

- **`pb.core`** holds all browser state in typed `skiff.model` aggregates. It
  has no knowledge of which Firefox era is active.
- **`pb.ui.requests`** defines the closed `spl::variant` of UI actions (tab
  lifecycle, navigation, focus, menu/panel commands, findbar, sidebar, era and
  density switching).
- **`pb.ui.era`** defines a closed set of Firefox UI eras. Each era supplies:
  - exact layout builders (`skiff.compose`) for toolbars, tabs, urlbar, panels,
    and window chrome;
  - exact design tokens (dimensions, radii, spacing, borders, shadows,
    typography, and Light/Dark/System palettes);
  - era-specific icon overrides and tab shapes (e.g., floating pills in Proton,
    top-accented rectangles in Photon, curved Bézier shoulders in Australis).
- Switching era, color scheme (`Light` / `Dark` / `System`), or density
  (`Compact` / `Normal` / `Touch`) rebuilds the chrome scene without restarting
  the engine or losing tabs.

### 2. Planned Firefox UI Eras

| Era | Reference | Defining Characteristics | Priority |
| --- | --- | --- | --- |
| **Proton** | Firefox 136+ / ESR 140 | Floating pill tabs (`4px` radius), Megabar URL bar, unified toolbar, native Sidebar + Vertical Tabs, Tab Groups, Tab Hover Preview, Proton AppMenu | **Implemented** |
| **Nova** | Firefox 2026 (`browser.nova.enabled`) | Soft high-radius (`10px`/`12px`) controls, lavender-indigo accent tokens, upstream Firefox 2026 `<g class="nova">` icon set, revamped Vertical Tabs Sidebar | **Implemented** |
| **Photon** | Firefox 57–88 | Full-height attached rectangular tabs with `2px` top accent line and vertical separators, dense `2px`-radius controls, classic Page Actions (`...`) inside Urlbar, classic Photon AppMenu | **Implemented** |
| **Australis** | Firefox 29–56 | Signature curved Bézier trapezoid tabs merging into the nav-bar, keyhole circular Back button overlapping the Location Bar, classic separate Search Bar, grid AppMenu | **Implemented** |

Additional eras (such as classic Firefox 3.6/4.0 desktop or mobile-focused
layouts when Android support begins) fit into the same `pb.ui.era` contract.

## Reference Fidelity & Assets (MPL-2.0)

To achieve true 1:1 visual parity rather than approximations:

- **Exact tokens from upstream Firefox.** Dimensions, paddings, radii, colors,
  hover/active/focus states, and animations are sourced directly from upstream
  Firefox theme stylesheets (`browser/themes/shared/`,
  `toolkit/themes/shared/design-system/tokens-shared.css`) at pinned revisions
  for each era.
- **Official SVG icons.** Standard 16×16 toolbar, tab, identity, and menu icons
  are taken from upstream Firefox (`MPL-2.0`, compatible with `AGPL-3.0-only`),
  embedded at compile time (`#embed` / constexpr path tables) and rendered at
  arbitrary HiDPI scales by Skia.
- **Attribution.** All upstream Firefox icons and token sources are recorded in
  `THIRD_PARTY_NOTICES.md` with exact upstream repository paths, revisions, and
  `MPL-2.0` license text.

## Viewport & Overlay Compositing

The web page viewport is a `skiff` scene node (`BrowserViewport`) painted from
frames supplied by `pb.engine` (off-screen rendering / shared GPU texture or
software surface).

Rendering the page inside the same `skiff`/Skia scene graph guarantees that all
Firefox chrome overlays — Urlbar results popup, AppMenu, Site Identity /
Tracking Protection panels, Downloads panel, Bookmarks popup, Context Menus,
Tab Hover Preview, Status Panel, and Tooltips — composite cleanly above web
content through `skiff`'s modal/overlay layers with unified pointer capture,
keyboard focus restoration, and zero X11/Wayland child-window Z-order glitches.

## Proton Baseline Specification (Initial Target)

Initial 1:1 target metrics (Proton Normal / Compact / Touch density, CSS px at
1x scale; finalized against pinned Firefox ESR 140 theme CSS during
implementation):

1. **Window Chrome & `TabsToolbar`:**
   - Client-side decorations (CSD) with window controls (minimize / maximize /
     close) inline on the tab strip, plus optional system titlebar mode.
   - Tab geometry: `min-height` `36px` (Normal) / `29px` (Compact) / `41px`
     (Touch), `4px` block margin, `4px` border radius, dynamic width `76px`–`225px`,
     pinned tab width `36px`.
   - Tab contents: favicon (or loading throbber), truncated title with horizontal
     alpha fade, audio/mute badge, hover/active close button, container color
     indicator bar (ready for Stage 2 containers).
   - Overflow scroll buttons, New Tab (`+`), List All Tabs dropdown, drag-to-reorder.
2. **`nav-bar`:**
   - Height `40px` (Normal) / `32px` (Compact); toolbar button hitbox `32×32px`
     (`4px` radius).
   - Controls (default order): Back, Forward, Reload/Stop, Unified **Urlbar**,
     Downloads, Sidebar toggle, Extensions/Tools placeholder, AppMenu (`≡`).
   - **Urlbar:** `32px` height (Normal) / `26px` (Compact), `4px` radius,
     optional Megabar breakout on focus, domain emphasis with dimmed scheme and
     path, left icons (Tracking Protection Shield + Site Identity), right page
     actions (Reader / Zoom badge / Bookmark Star), keyboard-navigable results
     popup.
3. **`PersonalToolbar` (Bookmarks Bar):**
   - Toggleable (`Ctrl+Shift+B`), `28px` height, bookmark items and folder
     popups.
4. **`Sidebar` & Vertical Tabs:**
   - Collapsible left/right sidebar matching Firefox 136+ revamped sidebar, with
     vertical tab strip mode (expanded with titles or collapsed icon-only rail)
     and History / Bookmarks panels.
5. **Bottom Chrome & Overlays:**
   - **`FindBar` (`Ctrl+F`):** search input, previous/next arrows, Highlight
     All, Match Case, Match Diacritics, Whole Words, match counter, close.
   - **`StatusPanel`:** bottom-left/right auto-flipping hovered-link URL pill.
   - **`AppMenu` (`≡`):** multi-view panel with inline Zoom bar (`- | 100% | +`),
     New Tab/Window, Bookmarks, History, Downloads, Settings, Help, Quit.
   - **`ContextMenu`:** native `skiff` popup menus for tabs, toolbars, and page
     targets.
   - **`TabHoverPreview`:** floating card with full title, host, and optional
     page thumbnail on tab hover.
6. **Internal Pages (`about:`):**
   - Core browser-owned pages (`about:preferences`, `about:config`,
     `about:newtab`, `about:downloads`) are designed to match Firefox's visual
     layout while rendered natively in `skiff` (zero extra web-engine overhead,
     direct typed access to `pb.core` preferences).

## Visual Parity Verification in CI

All builds and visual checks run on standard GitHub Actions runners
(`ubuntu-24.04`):

- **`desktop.yml`:** builds `progressive-browser` with Clang 23 + CMake 4.4 +
  Ninja + `cmake-everywhere` (`skiff`, `skiff-widgets`, `skiff-framework`,
  `SDL3`, `Skia`) and packages Linux artifacts.
- **`shoot.yml`:** builds with software Skia (`-DPB_GL=OFF`), runs under
  `Xvfb` at fixed resolutions (`1280x800`, `1440x900`, `800x600`), captures PNG
  screenshots across deterministic UI states (Proton/Photon/Australis,
  Light/Dark, Compact/Normal, focused Urlbar, open AppMenu, FindBar, Vertical
  Tabs), and uploads them as CI artifacts.
- **Firefox reference diff:** an optional CI job launches pinned headless
  Firefox with matching window dimensions and font configuration to generate
  side-by-side comparison sheets and pixel-diff metrics against our renders.

## Stage 1a Implementation Milestones

1. **M0 — Build & Screenshot Harness:** `CMakeLists.txt`, `cmake/` helpers
   (`import-std.cmake`, `get_cme.cmake`), `.github/workflows/desktop.yml` and
   `shoot.yml`, minimal `skiff`/SDL3 window rendering a verified screenshot in CI.
2. **M1 — Proton Static Chrome (1:1 Layout & Tokens):** pinned Firefox Proton
   tokens (Light/Dark, Compact/Normal), embedded MPL-2.0 SVG icons,
   `TabsToolbar`, `nav-bar` with Urlbar, `PersonalToolbar`, `StatusPanel`, and
   `BrowserViewport` placeholder, verified visually via `shoot.yml`.
3. **M2 — Interactive Chrome & Overlays:** tab open/close/switch/pin/reorder/
   overflow, editable Urlbar + dropdown popup, `FindBar`, `AppMenu`,
   `ContextMenu`, `TabHoverPreview`, keyboard shortcuts (`Ctrl+T`, `Ctrl+W`,
   `Ctrl+L`, `Ctrl+F`, `Ctrl+Tab`, `Ctrl+Shift+B`, etc.).
4. **M3 — Live Chromium Viewport (`pb.engine` + CEF):** implement the `pb.engine`
   C ABI backed by prebuilt Linux `libcef` (OSR frame into `BrowserViewport`,
   full pointer/wheel/keyboard/IME/navigation integration).
5. **M4 — Multi-Era Skins & Vertical Tabs:** Proton Sidebar + Vertical Tabs,
   followed by `pb.ui.era.photon` (Firefox 57–88) and `pb.ui.era.australis`
   (Firefox 29–56) sharing `pb.core` and `pb.engine`.
