// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:window: native Firefox desktop window chrome (Proton and Photon eras)
// rendered with skiff + Skia over SDL3.
export module pb.ui:window;

import std;
import skiff.scene;
import skiff.nodes;
import skiff.widgets.theme;
import skiff.widgets.textarea;
import pb.core;
import pb.requests;
import pb.engine;
import :tokens;
import :icons;

export namespace pb::ui {

namespace scene = skiff::scene;
namespace nodes = skiff::nodes;
namespace widgets = skiff::widgets;

struct url_sink {
  requests *asked = nullptr;
};

struct url_submit {
  std::shared_ptr<url_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked)
      sink->asked->ask(navigate{std::string(text)});
  }
};

struct click_catcher : scene::Node {
  requests *fSink = nullptr;
  std::optional<request> fAction;

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, std::optional<request> action,
                 float width, float height, bool shown) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = 0.0f,
                 .y = 0.0f,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = shown});
  }

  void forEachChild(auto &&) {}
};

struct chrome_button : scene::Node {
  nodes::Icon fIcon;
  requests *fSink = nullptr;
  std::optional<request> fAction;
  bool fEnabled = true;

  explicit chrome_button(nodes::IconShape shape)
      : fIcon(std::move(shape), 0u) {}

  [[nodiscard]] bool acceptsInput() const { return fEnabled; }
  [[nodiscard]] bool hoverChangesAppearance() const { return fEnabled; }
  [[nodiscard]] bool onClick(float, float) {
    if (fEnabled && fSink && fAction)
      fSink->ask(*fAction);
    return fEnabled;
  }

  void configure(requests *sink, std::optional<request> action, float x, float y,
                 float width, float height, float radius, float icon_size,
                 colour bg, colour hover_bg, colour icon_colour,
                 bool enabled = true, bool visible = true) {
    fSink = sink;
    fAction = std::move(action);
    fEnabled = enabled;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = radius,
                 .background = bg,
                 .hoverBackground = enabled ? hover_bg : bg,
                 .visible = visible});
    fIcon.setColour(icon_colour);
    fIcon.apply({.anchor = scene::anchor::kCentre,
                 .origin = scene::anchor::kCentre,
                 .width = icon_size,
                 .height = icon_size,
                 .relativeSize = scene::axes::kNone,
                 .visible = visible});
  }

  void set_shape(nodes::IconShape shape) { fIcon.setShape(std::move(shape)); }

  void forEachChild(auto &&f) { f(fIcon); }
};

struct tab_node : scene::Node {
  nodes::Box<> fTopAccent{0u};
  nodes::Box<> fSeparator{0u};
  nodes::Icon fFavicon{icons::globe(), 0u};
  nodes::Text fTitle{"", 12.5f, 0u, false};
  chrome_button fClose{icons::close_small()};

  requests *fSink = nullptr;
  tab_id fId{};

  tab_node() { fTitle.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink)
      fSink->ask(select_tab{fId});
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, const chrome_metrics &m,
                 const tab &one, bool selected, bool draw_separator,
                 float x, float y, float width, float height) {
    fSink = sink;
    fId = one.id;

    const colour bg = selected ? p.tab_selected_bg : 0u;
    const colour hover = selected ? p.tab_selected_bg : p.tab_hover_bg;
    scene::Spec tab_spec{
        .anchor = scene::anchor::kTopLeft,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .relativeSize = scene::axes::kNone,
        .cornerRadius = m.tab_radius,
        .background = bg,
        .hoverBackground = hover,
        .visible = true,
    };
    if (selected && m.floating_tabs) {
      if ((p.tab_selected_border >> 24) != 0)
        tab_spec.border = scene::Border{.colour = p.tab_selected_border, .width = 1.0f};
      if ((p.tab_selected_shadow >> 24) != 0)
        tab_spec.shadow = scene::Shadow{.colour = p.tab_selected_shadow, .offsetY = 1.0f};
    }
    this->apply(tab_spec);

    // Photon 2px top accent line on active tab.
    fTopAccent.setColour(p.tab_accent_line);
    fTopAccent.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = 0.0f,
                      .width = width,
                      .height = 2.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = selected && m.tab_top_accent});

    // Photon right vertical separator between inactive tabs.
    fSeparator.setColour(p.tab_separator);
    fSeparator.apply({.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = 0.0f,
                      .y = 0.0f,
                      .width = 1.0f,
                      .height = height - 12.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = draw_separator && m.tab_separators});

    // Favicon.
    fFavicon.setColour(selected ? p.icon : p.icon_dim);
    fFavicon.apply({.anchor = scene::anchor::kCentreLeft,
                    .origin = scene::anchor::kCentre,
                    .x = 18.0f,
                    .y = 0.0f,
                    .width = 14.0f,
                    .height = 14.0f,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});

    // Close button on the right of the tab.
    const float close_size = 20.0f;
    const float close_x = width - close_size - 7.0f;
    const float close_y = (height - close_size) * 0.5f;
    const bool show_close = width >= 92.0f || selected;
    fClose.configure(sink, close_tab{one.id}, close_x, close_y, close_size,
                     close_size, m.button_radius, 10.0f, 0u, p.button_hover_bg,
                     selected ? p.icon_dim : p.text_muted, true, show_close);

    // Tab title.
    const float title_left = 32.0f;
    const float title_right = show_close ? (close_size + 12.0f) : 10.0f;
    const float title_max = std::max(20.0f, width - title_left - title_right);
    fTitle.setText(one.title.empty() ? "New Tab" : one.title);
    fTitle.setFontSize(m.font_small);
    fTitle.setColour(selected ? p.text : p.text_dim);
    fTitle.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = title_left,
                  .y = 0.0f,
                  .maxWidth = title_max,
                  .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fTopAccent);
    f(fSeparator);
    f(fFavicon);
    f(fTitle);
    f(fClose);
  }
};

struct bookmark_node : scene::Node {
  nodes::Icon fIcon{icons::bookmark_star_small(), 0u};
  nodes::Text fLabel{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::string fUrl;

  bookmark_node() { fLabel.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && !fUrl.empty())
      fSink->ask(navigate{fUrl});
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, const chrome_metrics &m,
                 const bookmark_item &item, float x, float y, float width,
                 float height) {
    fSink = sink;
    fUrl = item.url;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    fIcon.setColour(p.icon_dim);
    fIcon.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentre,
                 .x = 12.0f,
                 .y = 0.0f,
                 .width = 12.0f,
                 .height = 12.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fLabel.setText(item.title);
    fLabel.setFontSize(m.font_small);
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 24.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(24.0f, width - 30.0f),
                  .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIcon);
    f(fLabel);
  }
};

struct menu_row : scene::Node {
  nodes::Text fLabel{"", 13.0f, 0u, false};
  nodes::Text fHint{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, const chrome_metrics &m,
                 std::string label, std::string hint, std::optional<request> action,
                 float x, float y, float width, float height) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = 0u,
                 .hoverBackground = p.popup_hover,
                 .visible = true});
    fLabel.setText(std::move(label));
    fLabel.setFontSize(m.font_ui);
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 12.0f,
                  .y = 0.0f,
                  .visible = true});
    fHint.setText(std::move(hint));
    fHint.setFontSize(m.font_small);
    fHint.setColour(p.text_muted);
    fHint.apply({.anchor = scene::anchor::kCentreRight,
                 .origin = scene::anchor::kCentreRight,
                 .x = -12.0f,
                 .y = 0.0f,
                 .visible = true});
  }

  void forEachChild(auto &&f) {
    f(fLabel);
    f(fHint);
  }
};

struct browser_window : scene::Node {
  // Chrome backgrounds.
  nodes::Box<> fFrameBg{0u};
  nodes::Box<> fNavBg{0u};
  nodes::Box<> fBookmarksBg{0u};
  nodes::Box<> fChromeSep{0u};

  // TabsToolbar controls.
  std::vector<std::unique_ptr<tab_node>> fTabs;
  chrome_button fNewTabBtn{icons::plus()};
  chrome_button fWinMinBtn{icons::win_minimize()};
  chrome_button fWinMaxBtn{icons::win_maximize()};
  chrome_button fWinCloseBtn{icons::win_close()};

  // NavBar controls.
  chrome_button fBackBtn{icons::back()};
  chrome_button fForwardBtn{icons::forward()};
  chrome_button fReloadBtn{icons::reload()};

  // Unified Firefox Urlbar.
  nodes::Box<> fUrlbarBox{0u};
  nodes::Icon fShieldIcon{icons::shield(), 0u};
  nodes::Icon fLockIcon{icons::lock(), 0u};
  nodes::Box<> fIdentitySep{0u};
  std::shared_ptr<url_sink> fUrlSink = std::make_shared<url_sink>();
  widgets::TextArea<url_submit> fUrlInput{
      widgets::Theme{}, "Search or enter address", url_submit{fUrlSink}};
  chrome_button fStarBtn{icons::star(false)};

  // Right NavBar controls.
  chrome_button fDownloadsBtn{icons::downloads()};
  chrome_button fSidebarBtn{icons::sidebar()};
  chrome_button fMenuBtn{icons::app_menu()};

  // Bookmarks bar items.
  std::vector<std::unique_ptr<bookmark_node>> fBookmarkNodes;

  // Sidebar (when toggled).
  nodes::Box<> fSidebarBg{0u};
  nodes::Box<> fSidebarSep{0u};
  nodes::Text fSidebarHeading{"Sidebar", 14.0f, 0u, true};
  nodes::Text fSidebarSub{"Vertical Tabs & Panels (M4)", 12.0f, 0u, false};

  // BrowserViewport placeholder (replaced by live Chromium/CEF OSR texture in M3).
  nodes::Box<> fViewportBg{0u};
  nodes::Box<> fCardBg{0u};
  nodes::Text fCardBrand{"Progressive Browser", 24.0f, 0u, true};
  nodes::Text fCardTitle{"", 15.0f, 0u, false};
  nodes::Text fCardUrl{"", 13.0f, 0u, false};
  nodes::Text fCardMeta{"", 12.5f, 0u, false};
  nodes::Text fCardEngine{"", 12.0f, 0u, false};

  // Firefox StatusPanel (bottom-left hovered URL / status pill).
  nodes::Box<> fStatusBox{0u};
  nodes::Text fStatusText{"", 11.5f, 0u, false};

  // AppMenu overlay (native skiff popup drawn above the viewport).
  click_catcher fDismissShade{};
  nodes::Box<> fMenuCard{0u};
  menu_row fMenuNewTab{};
  menu_row fMenuBookmarks{};
  menu_row fMenuTheme{};
  nodes::Box<> fMenuSep{0u};
  menu_row fMenuEraProton{};
  menu_row fMenuEraPhoton{};

  tab_id fSyncedTab{};
  std::string fSyncedUrl;

  browser_window() {
    this->apply({.fill = true});
    fUrlInput.setSingleLine(true);
    fCardTitle.setElided(true);
    fCardUrl.setElided(true);
    fStatusText.setElided(true);
  }

  void sync(const browser_state &state, float width, float height, requests *sink) {
    const chrome_palette p = palette_of(state.era, state.scheme);
    const chrome_metrics m = metrics_of(state.era, state.density);
    const tab *active = state.current_tab();

    fUrlSink->asked = sink;

    // 1. TabsToolbar.
    fFrameBg.setColour(p.frame_bg);
    fFrameBg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = 0.0f,
                    .width = width,
                    .height = m.tab_strip_height,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});

    // CSD window controls on the right of the tab strip.
    const float win_btn_w = 38.0f;
    const float win_btn_h = m.floating_tabs ? 30.0f : m.tab_strip_height;
    const float win_btn_y = (m.tab_strip_height - win_btn_h) * 0.5f;
    const float win_controls_w = win_btn_w * 3.0f + 8.0f;
    const float win_x0 = std::max(0.0f, width - win_btn_w * 3.0f - 4.0f);
    const float win_radius = m.floating_tabs ? 4.0f : 0.0f;
    fWinMinBtn.configure(sink, std::nullopt, win_x0, win_btn_y, win_btn_w,
                         win_btn_h, win_radius, 12.0f, 0u, p.button_hover_bg,
                         p.icon_dim, true, true);
    fWinMaxBtn.configure(sink, std::nullopt, win_x0 + win_btn_w, win_btn_y,
                         win_btn_w, win_btn_h, win_radius, 12.0f, 0u,
                         p.button_hover_bg, p.icon_dim, true, true);
    fWinCloseBtn.configure(sink, std::nullopt, win_x0 + win_btn_w * 2.0f,
                           win_btn_y, win_btn_w, win_btn_h, win_radius, 12.0f,
                           0u, p.close_hover_bg, p.icon_dim, true, true);

    // Compute Firefox-style dynamic tab width within [tab_min_width, tab_max_width].
    const float tab_left_pad = m.floating_tabs ? 8.0f : 0.0f;
    const float new_tab_btn_size = 28.0f;
    const float available_tabs_w =
        std::max(m.tab_min_width,
                 width - tab_left_pad - win_controls_w - new_tab_btn_size - 24.0f);
    const std::size_t tab_count = state.tabs.size();
    const float raw_tab_w =
        tab_count > 0
            ? (available_tabs_w -
               m.tab_gap * static_cast<float>(tab_count > 1 ? tab_count - 1 : 0)) /
                  static_cast<float>(tab_count)
            : m.tab_max_width;
    const float tab_w = std::clamp(raw_tab_w, m.tab_min_width, m.tab_max_width);

    while (fTabs.size() < tab_count)
      fTabs.push_back(std::make_unique<tab_node>());

    float tab_x = tab_left_pad;
    for (std::size_t i = 0; i < tab_count; ++i) {
      const tab &one = state.tabs[i];
      const bool selected = (one.id == state.active_tab);
      const bool next_selected =
          (i + 1 < tab_count) && (state.tabs[i + 1].id == state.active_tab);
      const bool draw_sep = !selected && !next_selected;
      fTabs[i]->configure(sink, p, m, one, selected, draw_sep, tab_x,
                          m.tab_margin_y, tab_w, m.tab_height);
      tab_x += tab_w + m.tab_gap;
    }
    for (std::size_t i = tab_count; i < fTabs.size(); ++i)
      fTabs[i]->hide();

    // New Tab (+) button right after the last tab.
    fNewTabBtn.configure(sink, new_tab{}, tab_x + 4.0f,
                         (m.tab_strip_height - new_tab_btn_size) * 0.5f,
                         new_tab_btn_size, new_tab_btn_size, m.button_radius,
                         13.0f, 0u, p.button_hover_bg, p.icon_dim, true, true);

    // 2. NavBar.
    const float nav_y = m.tab_strip_height;
    fNavBg.setColour(p.toolbar_bg);
    fNavBg.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 0.0f,
                  .y = nav_y,
                  .width = width,
                  .height = m.navbar_height,
                  .relativeSize = scene::axes::kNone,
                  .visible = true});

    const float btn_y = nav_y + (m.navbar_height - m.button_size) * 0.5f;
    const float btn_gap = 2.0f;
    float left_x = 8.0f;

    const bool can_back = active && active->can_go_back();
    const bool can_forward = active && active->can_go_forward();
    fBackBtn.configure(sink, go_back{}, left_x, btn_y, m.button_size,
                       m.button_size, m.button_radius, 15.0f, 0u,
                       p.button_hover_bg, can_back ? p.icon : p.icon_disabled,
                       can_back, true);
    left_x += m.button_size + btn_gap;
    fForwardBtn.configure(sink, go_forward{}, left_x, btn_y, m.button_size,
                          m.button_size, m.button_radius, 15.0f, 0u,
                          p.button_hover_bg,
                          can_forward ? p.icon : p.icon_disabled,
                          can_forward, true);
    left_x += m.button_size + btn_gap;
    fReloadBtn.configure(sink, reload_tab{}, left_x, btn_y, m.button_size,
                         m.button_size, m.button_radius, 15.0f, 0u,
                         p.button_hover_bg, p.icon, true, true);
    left_x += m.button_size + 10.0f;

    // Right toolbar buttons (Downloads, Sidebar, AppMenu).
    float right_x = width - 8.0f - m.button_size;
    fMenuBtn.configure(sink, toggle_app_menu{}, right_x, btn_y, m.button_size,
                       m.button_size, m.button_radius, 15.0f,
                       state.app_menu_open ? p.button_hover_bg : 0u,
                       p.button_hover_bg, p.icon, true, true);
    right_x -= m.button_size + btn_gap;
    fSidebarBtn.configure(sink, toggle_sidebar{}, right_x, btn_y, m.button_size,
                          m.button_size, m.button_radius, 15.0f,
                          state.sidebar_open ? p.button_hover_bg : 0u,
                          p.button_hover_bg, p.icon, true, true);
    right_x -= m.button_size + btn_gap;
    fDownloadsBtn.configure(sink, std::nullopt, right_x, btn_y, m.button_size,
                            m.button_size, m.button_radius, 15.0f, 0u,
                            p.button_hover_bg, p.icon_dim, true, true);

    // Unified Firefox Urlbar spanning between left and right nav buttons.
    const float urlbar_x = left_x;
    const float urlbar_w = std::max(180.0f, right_x - 10.0f - urlbar_x);
    const float urlbar_y = nav_y + (m.navbar_height - m.urlbar_height) * 0.5f;
    fUrlbarBox.setColour(p.urlbar_bg);
    fUrlbarBox.apply({.anchor = scene::anchor::kTopLeft,
                      .x = urlbar_x,
                      .y = urlbar_y,
                      .width = urlbar_w,
                      .height = m.urlbar_height,
                      .relativeSize = scene::axes::kNone,
                      .cornerRadius = m.urlbar_radius,
                      .border = scene::Border{.colour = p.urlbar_border, .width = 1.0f},
                      .visible = true});

    const float urlbar_cy = urlbar_y + m.urlbar_height * 0.5f;
    fShieldIcon.setColour(p.icon_dim);
    fShieldIcon.apply({.anchor = scene::anchor::kTopLeft,
                       .origin = scene::anchor::kCentre,
                       .x = urlbar_x + 15.0f,
                       .y = urlbar_cy,
                       .width = 14.0f,
                       .height = 14.0f,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});
    fLockIcon.setColour(p.icon_dim);
    fLockIcon.apply({.anchor = scene::anchor::kTopLeft,
                     .origin = scene::anchor::kCentre,
                     .x = urlbar_x + 37.0f,
                     .y = urlbar_cy,
                     .width = 14.0f,
                     .height = 14.0f,
                     .relativeSize = scene::axes::kNone,
                     .visible = true});
    fIdentitySep.setColour(p.tab_separator);
    fIdentitySep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = urlbar_x + 51.0f,
                        .y = urlbar_y + 7.0f,
                        .width = 1.0f,
                        .height = m.urlbar_height - 14.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = true});

    // Bookmark Star button inside Urlbar right edge.
    const float star_size = m.urlbar_height - 6.0f;
    const bool bookmarked = active && active->bookmarked;
    fStarBtn.set_shape(icons::star(bookmarked));
    fStarBtn.configure(sink, toggle_bookmark{},
                       urlbar_x + urlbar_w - star_size - 4.0f,
                       urlbar_y + 3.0f, star_size, star_size, m.button_radius,
                       14.0f, 0u, p.button_hover_bg,
                       bookmarked ? p.accent : p.icon_dim, true, true);

    // Editable Urlbar text area.
    widgets::Theme url_theme{};
    url_theme.fSurface = p.urlbar_bg;
    url_theme.fText = p.text;
    url_theme.fTextDim = p.text_dim;
    url_theme.fTextFaint = p.text_muted;
    url_theme.fAccent = p.accent;
    url_theme.fCorner = 0.0f;
    url_theme.fFontSize = m.font_url;
    url_theme.fRowHeight = m.urlbar_height - 6.0f;
    url_theme.fPaddingX = 6.0f;
    fUrlInput.setTheme(url_theme);
    const std::string active_url = active ? active->url : std::string{};
    if (fSyncedTab != state.active_tab || fSyncedUrl != active_url) {
      fUrlInput.setText(active_url);
      fSyncedTab = state.active_tab;
      fSyncedUrl = active_url;
    }
    const float input_x = urlbar_x + 56.0f;
    const float input_w = std::max(80.0f, urlbar_w - 56.0f - star_size - 10.0f);
    fUrlInput.apply({.anchor = scene::anchor::kTopLeft,
                     .x = input_x,
                     .y = urlbar_y + 3.0f,
                     .width = input_w,
                     .height = m.urlbar_height - 6.0f,
                     .relativeSize = scene::axes::kNone,
                     .background = 0u,
                     .visible = true});

    // 3. PersonalToolbar (Bookmarks bar).
    float chrome_bottom = nav_y + m.navbar_height;
    fBookmarksBg.setColour(p.toolbar_bg);
    fBookmarksBg.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 0.0f,
                        .y = chrome_bottom,
                        .width = width,
                        .height = m.bookmarks_height,
                        .relativeSize = scene::axes::kNone,
                        .visible = state.show_bookmarks_bar});

    while (fBookmarkNodes.size() < state.bookmarks.size())
      fBookmarkNodes.push_back(std::make_unique<bookmark_node>());
    if (state.show_bookmarks_bar) {
      float bx = 8.0f;
      const float bh = m.bookmarks_height - 4.0f;
      const float by = chrome_bottom + 2.0f;
      for (std::size_t i = 0; i < state.bookmarks.size(); ++i) {
        const bookmark_item &bm = state.bookmarks[i];
        const float bw =
            std::clamp(static_cast<float>(bm.title.size()) * 7.2f + 36.0f,
                       72.0f, 190.0f);
        if (bx + bw > width - 8.0f) {
          fBookmarkNodes[i]->hide();
          continue;
        }
        fBookmarkNodes[i]->configure(sink, p, m, bm, bx, by, bw, bh);
        bx += bw + 4.0f;
      }
      for (std::size_t i = state.bookmarks.size(); i < fBookmarkNodes.size(); ++i)
        fBookmarkNodes[i]->hide();
      chrome_bottom += m.bookmarks_height;
    } else {
      for (auto &bm : fBookmarkNodes)
        bm->hide();
    }

    // Chrome-to-content 1px separator.
    fChromeSep.setColour(p.chrome_separator);
    fChromeSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = chrome_bottom,
                      .width = width,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});
    const float content_y = chrome_bottom + 1.0f;
    const float content_h = std::max(40.0f, height - content_y);

    // 4. Optional Sidebar.
    const float sidebar_w = state.sidebar_open ? 240.0f : 0.0f;
    fSidebarBg.setColour(p.toolbar_bg);
    fSidebarBg.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = content_y,
                      .width = sidebar_w,
                      .height = content_h,
                      .relativeSize = scene::axes::kNone,
                      .visible = state.sidebar_open});
    fSidebarSep.setColour(p.chrome_separator);
    fSidebarSep.apply({.anchor = scene::anchor::kTopLeft,
                       .x = sidebar_w - 1.0f,
                       .y = content_y,
                       .width = 1.0f,
                       .height = content_h,
                       .relativeSize = scene::axes::kNone,
                       .visible = state.sidebar_open});
    fSidebarHeading.setColour(p.text);
    fSidebarHeading.apply({.anchor = scene::anchor::kTopLeft,
                           .x = 16.0f,
                           .y = content_y + 16.0f,
                           .visible = state.sidebar_open});
    fSidebarSub.setColour(p.text_muted);
    fSidebarSub.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 16.0f,
                       .y = content_y + 42.0f,
                       .visible = state.sidebar_open});

    // 5. BrowserViewport (placeholder surface until M3 Chromium/CEF OSR).
    const float vp_x = sidebar_w;
    const float vp_w = std::max(120.0f, width - sidebar_w);
    fViewportBg.setColour(p.viewport_bg);
    fViewportBg.apply({.anchor = scene::anchor::kTopLeft,
                       .x = vp_x,
                       .y = content_y,
                       .width = vp_w,
                       .height = content_h,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});

    const float card_w = std::min(620.0f, vp_w - 48.0f);
    const float card_h = 188.0f;
    const float card_x = vp_x + (vp_w - card_w) * 0.5f;
    const float card_y = content_y + std::max(36.0f, (content_h - card_h) * 0.36f);
    fCardBg.setColour(p.viewport_card_bg);
    fCardBg.apply({.anchor = scene::anchor::kTopLeft,
                   .x = card_x,
                   .y = card_y,
                   .width = card_w,
                   .height = card_h,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = m.popup_radius,
                   .border = scene::Border{.colour = p.viewport_card_border, .width = 1.0f},
                   .visible = true});

    fCardBrand.setColour(p.text);
    fCardBrand.apply({.anchor = scene::anchor::kTopLeft,
                      .x = card_x + 28.0f,
                      .y = card_y + 24.0f,
                      .visible = true});

    fCardTitle.setText(active ? active->title : "No open tab");
    fCardTitle.setColour(p.text_dim);
    fCardTitle.apply({.anchor = scene::anchor::kTopLeft,
                      .x = card_x + 28.0f,
                      .y = card_y + 64.0f,
                      .maxWidth = card_w - 56.0f,
                      .visible = true});

    fCardUrl.setText(active_url);
    fCardUrl.setColour(p.accent);
    fCardUrl.apply({.anchor = scene::anchor::kTopLeft,
                    .x = card_x + 28.0f,
                    .y = card_y + 92.0f,
                    .maxWidth = card_w - 56.0f,
                    .visible = true});

    std::string meta = "UI Era: ";
    meta += era_name(state.era);
    meta += "   |   Theme: ";
    meta += scheme_name(state.scheme);
    meta += "   |   Density: ";
    meta += density_name(state.density);
    fCardMeta.setText(std::move(meta));
    fCardMeta.setColour(p.text_dim);
    fCardMeta.apply({.anchor = scene::anchor::kTopLeft,
                     .x = card_x + 28.0f,
                     .y = card_y + 124.0f,
                     .visible = true});

    std::string engine_line = "Engine: ";
    engine_line += engine::stub_backend::backend_name();
    engine_line += "   |   Build: ";
    engine_line += PB_VERSION_STRING;
    fCardEngine.setText(std::move(engine_line));
    fCardEngine.setColour(p.text_muted);
    fCardEngine.apply({.anchor = scene::anchor::kTopLeft,
                       .x = card_x + 28.0f,
                       .y = card_y + 150.0f,
                       .visible = true});

    // 6. Firefox StatusPanel (bottom-left).
    const bool has_status = !state.status_text.empty();
    const float status_h = 22.0f;
    const float status_w =
        std::min(vp_w * 0.65f,
                 std::max(180.0f, static_cast<float>(state.status_text.size()) * 6.5f + 20.0f));
    fStatusBox.setColour(p.status_bg);
    fStatusBox.apply({.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = vp_x,
                      .y = 0.0f,
                      .width = status_w,
                      .height = status_h,
                      .relativeSize = scene::axes::kNone,
                      .corners = scene::Corners{.topRight = 4.0f},
                      .border = scene::Border{.colour = p.status_border, .width = 1.0f},
                      .visible = has_status});
    fStatusText.setText(state.status_text);
    fStatusText.setColour(p.text_dim);
    fStatusText.apply({.anchor = scene::anchor::kBottomLeft,
                       .origin = scene::anchor::kBottomLeft,
                       .x = vp_x + 8.0f,
                       .y = -4.0f,
                       .maxWidth = std::max(40.0f, status_w - 16.0f),
                       .visible = has_status});

    // 7. Native AppMenu overlay (drawn above the viewport).
    fDismissShade.configure(sink, close_popups{}, width, height,
                            state.app_menu_open);
    const float menu_w = 264.0f;
    const float row_h = 32.0f;
    const float menu_h = row_h * 5.0f + 25.0f;
    const float menu_x = std::max(8.0f, width - menu_w - 8.0f);
    const float menu_y = nav_y + m.navbar_height + 2.0f;
    fMenuCard.setColour(p.popup_bg);
    fMenuCard.apply({.anchor = scene::anchor::kTopLeft,
                     .x = menu_x,
                     .y = menu_y,
                     .width = menu_w,
                     .height = menu_h,
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = m.popup_radius,
                     .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
                     .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
                     .visible = state.app_menu_open});
    if (state.app_menu_open) {
      float ry = menu_y + 8.0f;
      const float rx = menu_x + 6.0f;
      const float rw = menu_w - 12.0f;
      fMenuNewTab.configure(sink, p, m, "New Tab", "Ctrl+T", new_tab{}, rx, ry,
                            rw, row_h);
      ry += row_h;
      fMenuBookmarks.configure(
          sink, p, m,
          state.show_bookmarks_bar ? "Hide Bookmarks Toolbar"
                                   : "Show Bookmarks Toolbar",
          "Ctrl+Shift+B", toggle_bookmarks_bar{}, rx, ry, rw, row_h);
      ry += row_h;
      fMenuTheme.configure(sink, p, m,
                           state.scheme == color_scheme::dark
                               ? "Switch to Light Theme"
                               : "Switch to Dark Theme",
                           "", toggle_scheme{}, rx, ry, rw, row_h);
      ry += row_h + 4.0f;
      fMenuSep.setColour(p.popup_separator);
      fMenuSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = menu_x + 1.0f,
                      .y = ry,
                      .width = menu_w - 2.0f,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});
      ry += 5.0f;
      fMenuEraProton.configure(sink, p, m, "UI Era: Proton (136+)",
                               state.era == ui_era::proton ? "Active" : "",
                               set_era{ui_era::proton}, rx, ry, rw, row_h);
      ry += row_h;
      fMenuEraPhoton.configure(sink, p, m, "UI Era: Photon (57-88)",
                               state.era == ui_era::photon ? "Active" : "",
                               set_era{ui_era::photon}, rx, ry, rw, row_h);
    } else {
      fMenuNewTab.apply({.visible = false});
      fMenuBookmarks.apply({.visible = false});
      fMenuTheme.apply({.visible = false});
      fMenuSep.apply({.visible = false});
      fMenuEraProton.apply({.visible = false});
      fMenuEraPhoton.apply({.visible = false});
    }
  }

  void forEachChild(auto &&f) {
    f(fFrameBg);
    for (auto &tab : fTabs)
      f(*tab);
    f(fNewTabBtn);
    f(fWinMinBtn);
    f(fWinMaxBtn);
    f(fWinCloseBtn);

    f(fNavBg);
    f(fBackBtn);
    f(fForwardBtn);
    f(fReloadBtn);
    f(fUrlbarBox);
    f(fShieldIcon);
    f(fLockIcon);
    f(fIdentitySep);
    f(fUrlInput);
    f(fStarBtn);
    f(fDownloadsBtn);
    f(fSidebarBtn);
    f(fMenuBtn);

    f(fBookmarksBg);
    for (auto &bm : fBookmarkNodes)
      f(*bm);
    f(fChromeSep);

    f(fSidebarBg);
    f(fSidebarSep);
    f(fSidebarHeading);
    f(fSidebarSub);

    f(fViewportBg);
    f(fCardBg);
    f(fCardBrand);
    f(fCardTitle);
    f(fCardUrl);
    f(fCardMeta);
    f(fCardEngine);

    f(fStatusBox);
    f(fStatusText);

    f(fDismissShade);
    f(fMenuCard);
    f(fMenuNewTab);
    f(fMenuBookmarks);
    f(fMenuTheme);
    f(fMenuSep);
    f(fMenuEraProton);
    f(fMenuEraPhoton);
  }
};

} // namespace pb::ui
