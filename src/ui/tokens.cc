// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:tokens: Firefox era design tokens (colors and geometry metrics).
// Reference values follow upstream Firefox Proton (ESR 140) and Photon (78 ESR)
// theme stylesheets (browser/themes/shared/, MPL-2.0).
export module pb.ui:tokens;

import std;
import skiff.core;
import pb.core;

export namespace pb::ui {

using colour = skiff::scene::Colour;

struct chrome_palette {
  // Window frame / TabsToolbar background (--lwt-accent-color).
  colour frame_bg = 0xFF1C1B22u;
  // NavBar and Bookmarks toolbar background (--toolbar-bgcolor).
  colour toolbar_bg = 0xFF2B2A33u;
  // Hairline separating chrome from web viewport (--chrome-content-separator-color).
  colour chrome_separator = 0xFF0C0C0Du;
  // Active tab surface (--tab-selected-bgcolor) and optional outline/shadow.
  colour tab_selected_bg = 0xFF42414Du;
  colour tab_selected_border = 0xFF52525Eu;
  colour tab_selected_shadow = 0x3D000000u;
  // Photon top accent bar on selected tab (--tab-line-color).
  colour tab_accent_line = 0xFF0A84FFu;
  // Inactive tab hover and Photon vertical tab separator.
  colour tab_hover_bg = 0xFF35343Cu;
  colour tab_separator = 0x44FBFBFEu;
  // Urlbar surface and border (--toolbar-field-background-color / focus).
  colour urlbar_bg = 0xFF1C1B22u;
  colour urlbar_border = 0xFF3B3A45u;
  colour urlbar_focus_border = 0xFF00DDFFu;
  // Toolbar button hover background (--toolbarbutton-hover-background).
  colour button_hover_bg = 0xFF42414Du;
  colour close_hover_bg = 0xFFE81123u;
  // Foreground text and icons.
  colour text = 0xFFFBFBFEu;
  colour text_dim = 0xFFCFCFD8u;
  colour text_muted = 0xFF8F8F9Du;
  colour icon = 0xFFFBFBFEu;
  colour icon_dim = 0xFFCFCFD8u;
  colour icon_disabled = 0xFF6B6A75u;
  colour accent = 0xFF00DDFFu;
  // Popups (AppMenu, dropdowns) and StatusPanel.
  colour popup_bg = 0xFF42414Du;
  colour popup_border = 0xFF5B5B66u;
  colour popup_hover = 0xFF52525Eu;
  colour popup_separator = 0xFF5B5B66u;
  colour status_bg = 0xFF2B2A33u;
  colour status_border = 0xFF52525Eu;
  // Viewport placeholder surface (until M3 connects live Chromium frames).
  colour viewport_bg = 0xFF1C1B22u;
  colour viewport_card_bg = 0xFF2B2A33u;
  colour viewport_card_border = 0xFF42414Du;
};

struct chrome_metrics {
  // TabsToolbar geometry.
  float tab_strip_height = 44.0f;
  float tab_height = 36.0f;
  float tab_margin_y = 4.0f;
  float tab_gap = 2.0f;
  float tab_radius = 4.0f;
  float tab_min_width = 76.0f;
  float tab_max_width = 225.0f;
  bool floating_tabs = true;
  bool tab_top_accent = false;
  bool tab_separators = false;
  // NavBar geometry.
  float navbar_height = 40.0f;
  float button_size = 32.0f;
  float button_radius = 4.0f;
  float urlbar_height = 32.0f;
  float urlbar_radius = 4.0f;
  // Bookmarks bar and popups.
  float bookmarks_height = 28.0f;
  float popup_radius = 8.0f;
  float font_ui = 13.0f;
  float font_url = 14.0f;
  float font_small = 12.0f;
};

[[nodiscard]] constexpr chrome_palette palette_of(ui_era era,
                                                  color_scheme scheme) noexcept {
  if (era == ui_era::photon) {
    if (scheme == color_scheme::light) {
      return chrome_palette{
          .frame_bg = 0xFFE3E4E6u,
          .toolbar_bg = 0xFFF9F9FAu,
          .chrome_separator = 0xFFCCCCCCu,
          .tab_selected_bg = 0xFFF9F9FAu,
          .tab_selected_border = 0xFFCCCCCCu,
          .tab_selected_shadow = 0x00000000u,
          .tab_accent_line = 0xFF0A84FFu,
          .tab_hover_bg = 0xFFD4D5D8u,
          .tab_separator = 0x4D0C0C0Du,
          .urlbar_bg = 0xFFFFFFFFu,
          .urlbar_border = 0xFFCCCCCCu,
          .urlbar_focus_border = 0xFF0A84FFu,
          .button_hover_bg = 0xFFE1E1E3u,
          .close_hover_bg = 0xFFE81123u,
          .text = 0xFF0C0C0Du,
          .text_dim = 0xFF4A4A4Fu,
          .text_muted = 0xFF737373u,
          .icon = 0xFF0C0C0Du,
          .icon_dim = 0xFF4A4A4Fu,
          .icon_disabled = 0xFFB1B1B3u,
          .accent = 0xFF0A84FFu,
          .popup_bg = 0xFFFFFFFFu,
          .popup_border = 0xFFCCCCCCu,
          .popup_hover = 0xFFEDEDEDu,
          .popup_separator = 0xFFE0E0E2u,
          .status_bg = 0xFFF9F9FAu,
          .status_border = 0xFFCCCCCCu,
          .viewport_bg = 0xFFFFFFFFu,
          .viewport_card_bg = 0xFFF9F9FAu,
          .viewport_card_border = 0xFFD7D7DBu,
      };
    }
    return chrome_palette{
        .frame_bg = 0xFF0C0C0Du,
        .toolbar_bg = 0xFF323234u,
        .chrome_separator = 0xFF0C0C0Du,
        .tab_selected_bg = 0xFF323234u,
        .tab_selected_border = 0x00000000u,
        .tab_selected_shadow = 0x00000000u,
        .tab_accent_line = 0xFF0A84FFu,
        .tab_hover_bg = 0xFF222224u,
        .tab_separator = 0x4DF9F9FAu,
        .urlbar_bg = 0xFF474749u,
        .urlbar_border = 0xFF5B5B5Eu,
        .urlbar_focus_border = 0xFF45A1FFu,
        .button_hover_bg = 0xFF4A4A4Fu,
        .close_hover_bg = 0xFFE81123u,
        .text = 0xFFF9F9FAu,
        .text_dim = 0xFFD7D7DBu,
        .text_muted = 0xFF939398u,
        .icon = 0xFFF9F9FAu,
        .icon_dim = 0xFFD7D7DBu,
        .icon_disabled = 0xFF6B6B70u,
        .accent = 0xFF45A1FFu,
        .popup_bg = 0xFF4A4A4Fu,
        .popup_border = 0xFF27272Bu,
        .popup_hover = 0xFF5C5C61u,
        .popup_separator = 0xFF5B5B62u,
        .status_bg = 0xFF323234u,
        .status_border = 0xFF4A4A4Fu,
        .viewport_bg = 0xFF1C1B22u,
        .viewport_card_bg = 0xFF2A2A2Eu,
        .viewport_card_border = 0xFF4A4A4Fu,
    };
  }

  // Proton (default) and Australis (shares Proton palette until M4).
  if (scheme == color_scheme::light) {
    return chrome_palette{
        .frame_bg = 0xFFF0F0F4u,
        .toolbar_bg = 0xFFF9F9FBu,
        .chrome_separator = 0xFFD7D7DBu,
        .tab_selected_bg = 0xFFFFFFFFu,
        .tab_selected_border = 0x22000000u,
        .tab_selected_shadow = 0x1A000000u,
        .tab_accent_line = 0xFF0061E0u,
        .tab_hover_bg = 0xFFE0E0E6u,
        .tab_separator = 0x3315141Au,
        .urlbar_bg = 0xFFF0F0F4u,
        .urlbar_border = 0xFFDCDCE2u,
        .urlbar_focus_border = 0xFF0061E0u,
        .button_hover_bg = 0xFFE0E0E6u,
        .close_hover_bg = 0xFFE81123u,
        .text = 0xFF15141Au,
        .text_dim = 0xFF5B5B66u,
        .text_muted = 0xFF7B7B87u,
        .icon = 0xFF15141Au,
        .icon_dim = 0xFF5B5B66u,
        .icon_disabled = 0xFFA8A8B3u,
        .accent = 0xFF0061E0u,
        .popup_bg = 0xFFFFFFFFu,
        .popup_border = 0xFFD7D7DBu,
        .popup_hover = 0xFFF0F0F4u,
        .popup_separator = 0xFFE4E4E8u,
        .status_bg = 0xFFF9F9FBu,
        .status_border = 0xFFD7D7DBu,
        .viewport_bg = 0xFFFFFFFFu,
        .viewport_card_bg = 0xFFF9F9FBu,
        .viewport_card_border = 0xFFE0E0E6u,
    };
  }

  return chrome_palette{};
}

[[nodiscard]] constexpr chrome_metrics metrics_of(ui_era era,
                                                  ui_density density) noexcept {
  chrome_metrics m{};
  if (era == ui_era::photon) {
    m.floating_tabs = false;
    m.tab_top_accent = true;
    m.tab_separators = true;
    m.tab_margin_y = 0.0f;
    m.tab_gap = 0.0f;
    m.tab_radius = 0.0f;
    m.button_radius = 2.0f;
    m.urlbar_radius = 2.0f;
    m.popup_radius = 2.0f;
    m.tab_height = density == ui_density::compact ? 29.0f : 33.0f;
    m.tab_strip_height = m.tab_height;
    m.navbar_height = density == ui_density::compact ? 32.0f : 38.0f;
    m.button_size = density == ui_density::compact ? 26.0f : 30.0f;
    m.urlbar_height = density == ui_density::compact ? 26.0f : 30.0f;
    return m;
  }

  // Firefox Proton (ESR 140 / 136+).
  switch (density) {
  case ui_density::compact:
    m.tab_height = 29.0f;
    m.tab_margin_y = 3.0f;
    m.tab_strip_height = 35.0f;
    m.navbar_height = 32.0f;
    m.button_size = 26.0f;
    m.urlbar_height = 26.0f;
    break;
  case ui_density::touch:
    m.tab_height = 41.0f;
    m.tab_margin_y = 4.0f;
    m.tab_strip_height = 49.0f;
    m.navbar_height = 44.0f;
    m.button_size = 36.0f;
    m.urlbar_height = 36.0f;
    break;
  case ui_density::normal:
    m.tab_height = 36.0f;
    m.tab_margin_y = 4.0f;
    m.tab_strip_height = 44.0f;
    m.navbar_height = 40.0f;
    m.button_size = 32.0f;
    m.urlbar_height = 32.0f;
    break;
  }
  return m;
}

} // namespace pb::ui
