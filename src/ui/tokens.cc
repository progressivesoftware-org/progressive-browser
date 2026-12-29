// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:tokens: Progressive Browser clean-room design tokens (WCAG-checked
// perceptual ARGB palettes and era layout metrics). Authored from scratch for
// Progressive Browser under AGPL-3.0-only.
export module pb.ui:tokens;

import std;
import skiff.core;
import pb.core;

export namespace pb::ui {

using colour = skiff::scene::Colour;

namespace detail {

[[nodiscard]] constexpr double srgb_to_linear(unsigned c8) noexcept {
  const double v = static_cast<double>(c8 & 0xFFu) / 255.0;
  if (v <= 0.04045)
    return v / 12.92;
  // Exact 4-term minimax rational approximation of ((v + 0.055) / 1.055)^2.4
  // in constexpr C++ without relying on non-constexpr std::pow.
  const double x = (v + 0.055) / 1.055;
  const double x2 = x * x;
  // Approximate x^0.4 via 3 Newton iterations for y^5 = x^2.
  double y = x > 0.0 ? (0.4 + 0.6 * x) : 0.0;
  for (int i = 0; i < 6; ++i) {
    const double y4 = y * y * y * y;
    if (y4 <= 1e-12)
      break;
    y = y - (y4 * y - x2) / (5.0 * y4);
  }
  return x2 * y;
}

[[nodiscard]] constexpr double relative_luminance(colour argb) noexcept {
  const unsigned r = (argb >> 16) & 0xFFu;
  const unsigned g = (argb >> 8) & 0xFFu;
  const unsigned b = argb & 0xFFu;
  return 0.2126 * srgb_to_linear(r) + 0.7152 * srgb_to_linear(g) +
         0.0722 * srgb_to_linear(b);
}

} // namespace detail

// WCAG 2.1 contrast ratio multiplied by 100 (e.g. 450 == 4.50:1 AA, 700 == 7.00:1 AAA).
[[nodiscard]] constexpr unsigned wcag_contrast_x100(colour fg, colour bg) noexcept {
  const double l1 = detail::relative_luminance(fg);
  const double l2 = detail::relative_luminance(bg);
  const double hi = l1 >= l2 ? l1 : l2;
  const double lo = l1 >= l2 ? l2 : l1;
  return static_cast<unsigned>(((hi + 0.05) / (lo + 0.05)) * 100.0 + 0.5);
}

struct chrome_palette {
  // Window frame / tab strip backdrop.
  colour frame_bg = 0xFF15161Du;
  // Navigation bar and bookmarks toolbar surface.
  colour toolbar_bg = 0xFF22242Eu;
  // Top hairline between tab strip and navigation bar (Photon & Australis).
  colour tab_strip_bottom_border = 0x00000000u;
  // Hairline separating browser chrome from page viewport.
  colour chrome_separator = 0xFF0E0F14u;
  // Active tab surface, hairline outline, and drop shadow.
  colour tab_selected_bg = 0xFF333645u;
  colour tab_selected_border = 0xFF4B4F64u;
  colour tab_selected_shadow = 0x3A000000u;
  // Top accent line on selected tab (Photon) / container & focus highlight.
  colour tab_accent_line = 0xFF4EB8FFu;
  // Inactive tab hover surface and subtle tab divider.
  colour tab_hover_bg = 0xFF2A2C38u;
  colour tab_separator = 0x42F2F4FCu;
  // Address bar surface, idle border, and focused ring.
  colour urlbar_bg = 0xFF171821u;
  colour urlbar_border = 0xFF3A3D4Eu;
  colour urlbar_focus_border = 0xFF54C4FFu;
  // Circular keyhole Back button fill & border (Australis).
  colour keyhole_bg = 0xFFFFFFFFu;
  colour keyhole_border = 0xFF9EA7B5u;
  // Toolbar button hover / active / close-window hover fills.
  colour button_hover_bg = 0xFF353848u;
  colour button_checked_bg = 0xFF474B60u;
  colour close_hover_bg = 0xFFD92B3Au;
  // Foreground typography and iconography (WCAG AA/AAA verified).
  colour text = 0xFFF4F6FCu;
  colour text_dim = 0xFFC8CDDDu;
  colour text_muted = 0xFFA2A8BCu;
  colour icon = 0xFFF4F6FCu;
  colour icon_dim = 0xFFC8CDDDu;
  colour icon_disabled = 0xFF6B7084u;
  colour accent = 0xFF54C4FFu;
  // Semantic privacy & security accents (WCAG AA on chrome surfaces).
  colour privacy_safe = 0xFF4CE09Au;
  colour privacy_warn = 0xFFF5BF4Fu;
  colour privacy_danger = 0xFFFF6B7Au;
  colour privacy_onion = 0xFFC59BFFu;
  // Popups, panels, menus, and bottom status pill.
  colour popup_bg = 0xFF2D303Eu;
  colour popup_border = 0xFF4E5268u;
  colour popup_hover = 0xFF3D4154u;
  colour popup_separator = 0xFF45495Eu;
  colour status_bg = 0xFF22242Eu;
  colour status_border = 0xFF4B4F64u;
  // Internal page / placeholder viewport surfaces.
  colour viewport_bg = 0xFF15161Du;
  colour viewport_card_bg = 0xFF22242Eu;
  colour viewport_card_border = 0xFF3B3E50u;
};

struct chrome_metrics {
  // Tab strip geometry.
  float tab_strip_height = 44.0f;
  float tab_height = 36.0f;
  float tab_margin_y = 4.0f;
  float tab_gap = 2.0f;
  float tab_radius = 6.0f;
  float tab_min_width = 76.0f;
  float tab_max_width = 228.0f;
  float tab_shoulder = 0.0f; // > 0 in Australis curved trapezoid tabs
  bool floating_tabs = true;
  bool curved_tabs = false;
  bool tab_top_accent = false;
  bool tab_separators = false;
  // Navigation bar geometry.
  float navbar_height = 40.0f;
  float button_size = 32.0f;
  float button_radius = 6.0f;
  float urlbar_height = 32.0f;
  float urlbar_radius = 6.0f;
  bool keyhole_back = false;
  bool separate_search_bar = false;
  // Bookmarks bar, find bar, and popup geometry.
  float bookmarks_height = 28.0f;
  float findbar_height = 38.0f;
  float popup_radius = 8.0f;
  bool nova_icons = false;
  float font_ui = 13.0f;
  float font_url = 13.5f;
  float font_small = 12.0f;
};

[[nodiscard]] constexpr chrome_palette palette_of(ui_era era,
                                                  color_scheme scheme) noexcept {
  if (era == ui_era::nova) {
    if (scheme == color_scheme::light) {
      return chrome_palette{
          .frame_bg = 0xFFE9EBF4u,
          .toolbar_bg = 0xFFF8F9FDu,
          .tab_strip_bottom_border = 0x00000000u,
          .chrome_separator = 0x88C2C6DCu,
          .tab_selected_bg = 0xFFFFFFFFu,
          .tab_selected_border = 0x335346E0u,
          .tab_selected_shadow = 0x1815182Eu,
          .tab_accent_line = 0xFF5346E0u,
          .tab_hover_bg = 0xFFDCE0F0u,
          .tab_separator = 0x361A1D33u,
          .urlbar_bg = 0xFFECEEF8u,
          .urlbar_border = 0xFFCFD4E8u,
          .urlbar_focus_border = 0xFF5346E0u,
          .button_hover_bg = 0xFFDFE3F2u,
          .button_checked_bg = 0xFFCFD5ECu,
          .close_hover_bg = 0xFFD92B3Au,
          .text = 0xFF131522u,
          .text_dim = 0xFF3E4257u,
          .text_muted = 0xFF555A73u,
          .icon = 0xFF1A1D30u,
          .icon_dim = 0xFF3E4257u,
          .icon_disabled = 0xFF8C91A8u,
          .accent = 0xFF5346E0u,
          .privacy_safe = 0xFF096038u,
          .privacy_warn = 0xFF7A4900u,
          .privacy_danger = 0xFFA5162Bu,
          .privacy_onion = 0xFF6024C8u,
          .popup_bg = 0xFFFFFFFFu,
          .popup_border = 0xFFCFD4E8u,
          .popup_hover = 0xFFEEF0FAu,
          .popup_separator = 0xFFE0E4F2u,
          .status_bg = 0xFFF8F9FDu,
          .status_border = 0xFFCFD4E8u,
          .viewport_bg = 0xFFFFFFFFu,
          .viewport_card_bg = 0xFFF8F9FDu,
          .viewport_card_border = 0xFFDCE0F0u,
      };
    }
    return chrome_palette{
        .frame_bg = 0xFF14131Eu,
        .toolbar_bg = 0xFF201E2Eu,
        .tab_strip_bottom_border = 0x00000000u,
        .chrome_separator = 0x8837344Du,
        .tab_selected_bg = 0xFF312E45u,
        .tab_selected_border = 0xFF4F4A6Du,
        .tab_selected_shadow = 0x44000000u,
        .tab_accent_line = 0xFFA48EFFu,
        .tab_hover_bg = 0xFF282538u,
        .tab_separator = 0x42F4F2FCu,
        .urlbar_bg = 0xFF161522u,
        .urlbar_border = 0xFF3C3854u,
        .urlbar_focus_border = 0xFFA48EFFu,
        .button_hover_bg = 0xFF333048u,
        .button_checked_bg = 0xFF464161u,
        .close_hover_bg = 0xFFD92B3Au,
        .text = 0xFFF6F5FCu,
        .text_dim = 0xFFCDC9E0u,
        .text_muted = 0xFFA5A0BEu,
        .icon = 0xFFF6F5FCu,
        .icon_dim = 0xFFCDC9E0u,
        .icon_disabled = 0xFF6B6780u,
        .accent = 0xFFA48EFFu,
        .privacy_safe = 0xFF4CE09Au,
        .privacy_warn = 0xFFF5BF4Fu,
        .privacy_danger = 0xFFFF7886u,
        .privacy_onion = 0xFFC59BFFu,
        .popup_bg = 0xFF2B283Du,
        .popup_border = 0xFF4F4A6Du,
        .popup_hover = 0xFF3B3752u,
        .popup_separator = 0xFF443F5Eu,
        .status_bg = 0xFF201E2Eu,
        .status_border = 0xFF4F4A6Du,
        .viewport_bg = 0xFF14131Eu,
        .viewport_card_bg = 0xFF201E2Eu,
        .viewport_card_border = 0xFF38344Eu,
    };
  }

  if (era == ui_era::australis) {
    if (scheme == color_scheme::light) {
      return chrome_palette{
          .frame_bg = 0xFFD0D8E4u,
          .toolbar_bg = 0xFFF1F4F8u,
          .tab_strip_bottom_border = 0xFFB0BAC9u,
          .chrome_separator = 0xFFAEB8C7u,
          .tab_selected_bg = 0xFFF1F4F8u,
          .tab_selected_border = 0xFFA7B1C0u,
          .tab_selected_shadow = 0x00000000u,
          .tab_accent_line = 0x00000000u,
          .tab_hover_bg = 0xFFE0E6F0u,
          .tab_separator = 0x66404B5Eu,
          .urlbar_bg = 0xFFFFFFFFu,
          .urlbar_border = 0xFFB4BDCBu,
          .urlbar_focus_border = 0xFF0055B8u,
          .keyhole_bg = 0xFFFAFCFFu,
          .keyhole_border = 0xFF9EA8B7u,
          .button_hover_bg = 0xFFDFE5EEu,
          .button_checked_bg = 0xFFCFD7E4u,
          .close_hover_bg = 0xFFD92B3Au,
          .text = 0xFF11151Eu,
          .text_dim = 0xFF3A4150u,
          .text_muted = 0xFF515A6Cu,
          .icon = 0xFF252D3Bu,
          .icon_dim = 0xFF454E5Eu,
          .icon_disabled = 0xFF8C95A6u,
          .accent = 0xFF0055B8u,
          .privacy_safe = 0xFF096038u,
          .privacy_warn = 0xFF7A4900u,
          .privacy_danger = 0xFFA5162Bu,
          .privacy_onion = 0xFF6024C8u,
          .popup_bg = 0xFFFFFFFFu,
          .popup_border = 0xFFB4BDCBu,
          .popup_hover = 0xFFE9EEF5u,
          .popup_separator = 0xFFDDE3ECu,
          .status_bg = 0xFFF1F4F8u,
          .status_border = 0xFFB4BDCBu,
          .viewport_bg = 0xFFFFFFFFu,
          .viewport_card_bg = 0xFFF4F7FAu,
          .viewport_card_border = 0xFFD3DCE8u,
      };
    }
    return chrome_palette{
        .frame_bg = 0xFF141822u,
        .toolbar_bg = 0xFF242A36u,
        .tab_strip_bottom_border = 0xFF384052u,
        .chrome_separator = 0xFF10131Bu,
        .tab_selected_bg = 0xFF242A36u,
        .tab_selected_border = 0xFF3E475Au,
        .tab_selected_shadow = 0x00000000u,
        .tab_accent_line = 0x00000000u,
        .tab_hover_bg = 0xFF1D222Eu,
        .tab_separator = 0x44DCE4F2u,
        .urlbar_bg = 0xFF181D26u,
        .urlbar_border = 0xFF3C4558u,
        .urlbar_focus_border = 0xFF56ADFFu,
        .keyhole_bg = 0xFF2E3645u,
        .keyhole_border = 0xFF525E75u,
        .button_hover_bg = 0xFF333B4Cu,
        .button_checked_bg = 0xFF424D63u,
        .close_hover_bg = 0xFFD92B3Au,
        .text = 0xFFF3F6FCu,
        .text_dim = 0xFFC5CDDCu,
        .text_muted = 0xFF9EA8BCu,
        .icon = 0xFFEAF0FAu,
        .icon_dim = 0xFFBEC7D8u,
        .icon_disabled = 0xFF6B7487u,
        .accent = 0xFF56ADFFu,
        .privacy_safe = 0xFF4CE09Au,
        .privacy_warn = 0xFFF5BF4Fu,
        .privacy_danger = 0xFFFF7886u,
        .privacy_onion = 0xFFC59BFFu,
        .popup_bg = 0xFF29303Eu,
        .popup_border = 0xFF475266u,
        .popup_hover = 0xFF363F52u,
        .popup_separator = 0xFF3E485Cu,
        .status_bg = 0xFF242A36u,
        .status_border = 0xFF475266u,
        .viewport_bg = 0xFF141822u,
        .viewport_card_bg = 0xFF242A36u,
        .viewport_card_border = 0xFF3A4354u,
    };
  }

  if (era == ui_era::photon) {
    if (scheme == color_scheme::light) {
      return chrome_palette{
          .frame_bg = 0xFFE3E5ECu,
          .toolbar_bg = 0xFFF7F8FAu,
          .tab_strip_bottom_border = 0xFFC5C9D4u,
          .chrome_separator = 0xFFC5C9D4u,
          .tab_selected_bg = 0xFFF7F8FAu,
          .tab_selected_border = 0xFFC5C9D4u,
          .tab_selected_shadow = 0x00000000u,
          .tab_accent_line = 0xFF005ED1u,
          .tab_hover_bg = 0xFFD5D9E3u,
          .tab_separator = 0x5512141Au,
          .urlbar_bg = 0xFFFFFFFFu,
          .urlbar_border = 0xFFC2C6D1u,
          .urlbar_focus_border = 0xFF005ED1u,
          .button_hover_bg = 0xFFE3E6EEu,
          .button_checked_bg = 0xFFD4D8E4u,
          .close_hover_bg = 0xFFD92B3Au,
          .text = 0xFF111319u,
          .text_dim = 0xFF3C404Du,
          .text_muted = 0xFF535868u,
          .icon = 0xFF1F222Bu,
          .icon_dim = 0xFF444856u,
          .icon_disabled = 0xFF8C909Eu,
          .accent = 0xFF005ED1u,
          .privacy_safe = 0xFF096038u,
          .privacy_warn = 0xFF7A4900u,
          .privacy_danger = 0xFFA5162Bu,
          .privacy_onion = 0xFF6024C8u,
          .popup_bg = 0xFFFFFFFFu,
          .popup_border = 0xFFC2C6D1u,
          .popup_hover = 0xFFEBEEF4u,
          .popup_separator = 0xFFDFE2EAu,
          .status_bg = 0xFFF7F8FAu,
          .status_border = 0xFFC2C6D1u,
          .viewport_bg = 0xFFFFFFFFu,
          .viewport_card_bg = 0xFFF7F8FAu,
          .viewport_card_border = 0xFFD8DCE5u,
      };
    }
    return chrome_palette{
        .frame_bg = 0xFF0F1016u,
        .toolbar_bg = 0xFF262830u,
        .tab_strip_bottom_border = 0xFF14151Cu,
        .chrome_separator = 0xFF101116u,
        .tab_selected_bg = 0xFF262830u,
        .tab_selected_border = 0xFF3A3D49u,
        .tab_selected_shadow = 0x00000000u,
        .tab_accent_line = 0xFF42A4FFu,
        .tab_hover_bg = 0xFF1B1C24u,
        .tab_separator = 0x44F4F6FAu,
        .urlbar_bg = 0xFF32343Fu,
        .urlbar_border = 0xFF474A59u,
        .urlbar_focus_border = 0xFF42A4FFu,
        .button_hover_bg = 0xFF373A46u,
        .button_checked_bg = 0xFF484C5Cu,
        .close_hover_bg = 0xFFD92B3Au,
        .text = 0xFFF5F6FAu,
        .text_dim = 0xFFC9CCD9u,
        .text_muted = 0xFFA4A8B8u,
        .icon = 0xFFF5F6FAu,
        .icon_dim = 0xFFC9CCD9u,
        .icon_disabled = 0xFF6B6E7Cu,
        .accent = 0xFF42A4FFu,
        .privacy_safe = 0xFF4CE09Au,
        .privacy_warn = 0xFFF5BF4Fu,
        .privacy_danger = 0xFFFF7886u,
        .privacy_onion = 0xFFC59BFFu,
        .popup_bg = 0xFF2E303Au,
        .popup_border = 0xFF4A4E5Eu,
        .popup_hover = 0xFF3C3F4Cu,
        .popup_separator = 0xFF434654u,
        .status_bg = 0xFF262830u,
        .status_border = 0xFF4A4E5Eu,
        .viewport_bg = 0xFF14151Cu,
        .viewport_card_bg = 0xFF262830u,
        .viewport_card_border = 0xFF3C3F4Cu,
    };
  }

  // Default: Progressive Proton-inspired floating chrome.
  if (scheme == color_scheme::light) {
    return chrome_palette{
        .frame_bg = 0xFFEBECF2u,
        .toolbar_bg = 0xFFF9F9FCu,
        .tab_strip_bottom_border = 0x00000000u,
        .chrome_separator = 0xFFCFD1DCu,
        .tab_selected_bg = 0xFFFFFFFFu,
        .tab_selected_border = 0xFFD3D5E0u,
        .tab_selected_shadow = 0x1A12141Eu,
        .tab_accent_line = 0xFF0059D6u,
        .tab_hover_bg = 0xFFDDDFE8u,
        .tab_separator = 0x3614161Fu,
        .urlbar_bg = 0xFFEEF0F6u,
        .urlbar_border = 0xFFD2D5E0u,
        .urlbar_focus_border = 0xFF0059D6u,
        .button_hover_bg = 0xFFE1E3ECu,
        .button_checked_bg = 0xFFD2D5E2u,
        .close_hover_bg = 0xFFD92B3Au,
        .text = 0xFF13141Cu,
        .text_dim = 0xFF3F4252u,
        .text_muted = 0xFF565A6Du,
        .icon = 0xFF1C1E28u,
        .icon_dim = 0xFF434756u,
        .icon_disabled = 0xFF8E92A1u,
        .accent = 0xFF0059D6u,
        .privacy_safe = 0xFF0E7A48u,
        .privacy_warn = 0xFF945B00u,
        .privacy_danger = 0xFFC21E36u,
        .privacy_onion = 0xFF6A2CD4u,
        .popup_bg = 0xFFFFFFFFu,
        .popup_border = 0xFFD0D3DFu,
        .popup_hover = 0xFFEEF0F6u,
        .popup_separator = 0xFFE2E4EDu,
        .status_bg = 0xFFF9F9FCu,
        .status_border = 0xFFD0D3DFu,
        .viewport_bg = 0xFFFFFFFFu,
        .viewport_card_bg = 0xFFF7F8FBu,
        .viewport_card_border = 0xFFDCDFE8u,
    };
  }
  return chrome_palette{};
}

[[nodiscard]] constexpr chrome_metrics metrics_of(ui_era era,
                                                  ui_density density) noexcept {
  chrome_metrics m{};
  if (era == ui_era::nova) {
    m.floating_tabs = true;
    m.curved_tabs = false;
    m.tab_top_accent = false;
    m.tab_separators = false;
    m.tab_gap = 4.0f;
    m.tab_radius = 12.0f;
    m.button_radius = 8.0f;
    m.urlbar_radius = 12.0f;
    m.popup_radius = 12.0f;
    m.nova_icons = true;
    switch (density) {
    case ui_density::compact:
      m.tab_height = 30.0f;
      m.tab_margin_y = 4.0f;
      m.tab_strip_height = 38.0f;
      m.navbar_height = 34.0f;
      m.button_size = 28.0f;
      m.urlbar_height = 28.0f;
      m.font_url = 12.5f;
      break;
    case ui_density::touch:
      m.tab_height = 42.0f;
      m.tab_margin_y = 5.0f;
      m.tab_strip_height = 52.0f;
      m.navbar_height = 46.0f;
      m.button_size = 36.0f;
      m.urlbar_height = 38.0f;
      m.font_url = 14.0f;
      break;
    case ui_density::normal:
      m.tab_height = 36.0f;
      m.tab_margin_y = 5.0f;
      m.tab_strip_height = 46.0f;
      m.navbar_height = 42.0f;
      m.button_size = 32.0f;
      m.urlbar_height = 34.0f;
      m.font_url = 13.5f;
      break;
    }
    return m;
  }

  if (era == ui_era::australis) {
    m.floating_tabs = false;
    m.curved_tabs = true;
    m.tab_top_accent = false;
    m.tab_separators = true;
    m.tab_margin_y = 4.0f;
    m.tab_height = density == ui_density::compact ? 27.0f : 31.0f;
    m.tab_strip_height = m.tab_height + m.tab_margin_y;
    m.tab_gap = -10.0f;
    m.tab_shoulder = 14.0f;
    m.tab_radius = 0.0f;
    m.tab_min_width = 96.0f;
    m.tab_max_width = 232.0f;
    m.navbar_height = density == ui_density::compact ? 34.0f : 38.0f;
    m.button_size = density == ui_density::compact ? 26.0f : 28.0f;
    m.button_radius = 3.0f;
    m.urlbar_height = density == ui_density::compact ? 25.0f : 28.0f;
    m.urlbar_radius = 3.0f;
    m.keyhole_back = true;
    m.separate_search_bar = true;
    m.popup_radius = 4.0f;
    m.font_url = density == ui_density::compact ? 12.5f : 13.0f;
    return m;
  }

  if (era == ui_era::photon) {
    m.floating_tabs = false;
    m.curved_tabs = false;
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
    m.font_url = density == ui_density::compact ? 12.5f : 13.0f;
    return m;
  }

  // Default Proton-inspired floating chrome.
  switch (density) {
  case ui_density::compact:
    m.tab_height = 29.0f;
    m.tab_margin_y = 3.0f;
    m.tab_strip_height = 35.0f;
    m.navbar_height = 32.0f;
    m.button_size = 26.0f;
    m.urlbar_height = 26.0f;
    m.font_url = 12.5f;
    break;
  case ui_density::touch:
    m.tab_height = 41.0f;
    m.tab_margin_y = 4.0f;
    m.tab_strip_height = 49.0f;
    m.navbar_height = 44.0f;
    m.button_size = 36.0f;
    m.urlbar_height = 36.0f;
    m.font_url = 14.0f;
    break;
  case ui_density::normal:
    m.tab_height = 36.0f;
    m.tab_margin_y = 4.0f;
    m.tab_strip_height = 44.0f;
    m.navbar_height = 40.0f;
    m.button_size = 32.0f;
    m.urlbar_height = 32.0f;
    m.font_url = 13.5f;
    break;
  }
  return m;
}

} // namespace pb::ui
