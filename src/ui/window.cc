// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:window: native multi-era Firefox desktop window chrome (Proton, Photon,
// and Australis) rendered with skiff + Skia over SDL3.
export module pb.ui:window;

import std;
import skia;
import skiff.paint;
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

[[nodiscard]] inline float measure_ui_text(std::string_view text, float size) {
  if (text.empty())
    return 0.0f;
  if (skia::SkFont *base = skiff::paint::defaultFont()) {
    skia::SkFont sized(*base);
    sized.setSize(size);
    const float w = skiff::paint::fonts().measure(sized, text);
    if (w > 1.0f)
      return w;
  }
  return static_cast<float>(text.size()) * size * 0.62f;
}

// TextArea draws single-line text at y = box.top + 6 + fontSize (kPadY = 6).
// Aligning the optical glyph center (baseline - 0.36 * fontSize) to center_y
// keeps text vertically centered across Normal, Compact, Photon, and Australis.
[[nodiscard]] constexpr float textarea_top_for_center(float center_y,
                                                      float font_size) noexcept {
  return center_y - (6.0f + 0.64f * font_size);
}

struct text_sink {
  requests *asked = nullptr;
};

struct url_submit {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked)
      sink->asked->ask(navigate{std::string(text)});
  }
};

struct search_submit_cb {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked)
      sink->asked->ask(search_submit{std::string(text)});
  }
};

struct find_submit_cb {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked)
      sink->asked->ask(find_query_submit{std::string(text)});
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

// Live Chromium/CEF off-screen rendering viewport node inside the skiff scene.
// Paints RGBA frames from pb.engine as SkImage and forwards pointer/wheel/key
// events directly to the active Chromium tab.
struct browser_viewport : scene::Node {
  engine::live_backend *fEngine = nullptr;
  tab_id fTab{};
  std::uint64_t fUploadedRev = 0;
  skia::Sp<skia::SkImage> fFrame;
  std::vector<std::uint8_t> fScratch;

  [[nodiscard]] bool has_frame() const noexcept { return fFrame != nullptr; }

  [[nodiscard]] bool acceptsInput() const {
    return fEngine != nullptr && fEngine->is_live();
  }

  bool sync_frame(engine::live_backend *eng, tab_id active, float x, float y,
                  float width, float height) {
    fEngine = eng;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    if (!fEngine || !fEngine->is_live()) {
      fFrame.reset();
      fUploadedRev = 0;
      return false;
    }
    if (fTab != active) {
      fTab = active;
      fUploadedRev = 0;
      fFrame.reset();
    }
    const int iw = std::max(1, static_cast<int>(std::lround(width)));
    const int ih = std::max(1, static_cast<int>(std::lround(height)));
    fEngine->resize(fTab, iw, ih);

    int fw = 0, fh = 0;
    if (fEngine->copy_frame_if_newer(fTab, fUploadedRev, fScratch, fw, fh)) {
      fFrame = skia::imageFromRGBA(fw, fh, fScratch.data());
      this->markDamaged();
      return true;
    }
    return false;
  }

  template <class P> void drawSelf(P &p, float alpha) {
    if (fFrame)
      p.image(fFrame.get(), fState.fBounds, alpha);
  }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::move &at,
                 scene::PointerReply &) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    fEngine->mouse_move(fTab, lx, ly, false);
  }

  void onPointer(scene::phase::target, const scene::pointer::down &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    fEngine->mouse_button(fTab, lx, ly, at.button, false);
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::up &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    fEngine->mouse_button(fTab, lx, ly, at.button, true);
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    fEngine->mouse_wheel(fTab, lx, ly, static_cast<int>(at.dx * 120.0f),
                         static_cast<int>(at.dy * 120.0f));
    reply.handle();
  }

  using Node::onKey;
  void onKey(scene::phase::target, const scene::key::down &press,
             scene::Reply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    namespace keys = scene::keys;
    int vk = 0;
    if (press.key == keys::kEnter) vk = 0x0D;
    else if (press.key == keys::kBackspace) vk = 0x08;
    else if (press.key == keys::kTab) vk = 0x09;
    else if (press.key == keys::kLeft) vk = 0x25;
    else if (press.key == keys::kUp) vk = 0x26;
    else if (press.key == keys::kRight) vk = 0x27;
    else if (press.key == keys::kDown) vk = 0x28;
    else if (press.key == keys::kHome) vk = 0x24;
    else if (press.key == keys::kEnd) vk = 0x23;
    else if (press.key == keys::kDelete) vk = 0x2E;
    if (vk != 0) {
      fEngine->key(fTab, vk, 0u, true);
      fEngine->key(fTab, vk, 0u, false);
      reply.handle();
    }
  }

  using Node::onText;
  void onText(scene::phase::target, const scene::text::commit &typed,
              scene::Reply &reply) {
    if (!fEngine || !fEngine->is_live() || typed.text.empty())
      return;
    fEngine->text_commit(fTab, typed.text);
    reply.handle();
  }

  void forEachChild(auto &&) {}
};

// Curved Bezier trapezoid tab background used by Firefox Australis (29-56).
struct australis_tab_bg : scene::Node {
  colour fFill = 0u;
  colour fBorder = 0u;
  float fShoulder = 14.0f;

  void configure(colour fill, colour border, float shoulder, float width,
                 float height, bool visible) {
    if (fFill != fill || fBorder != border || fShoulder != shoulder) {
      fFill = fill;
      fBorder = border;
      fShoulder = shoulder;
      this->markDamaged();
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = 0.0f,
                 .y = 0.0f,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .visible = visible});
  }

  template <class P> void drawSelf(P &p, float alpha) {
    const skia::SkRect &box = fState.fBounds;
    const float w = box.width();
    const float h = box.height();
    if (w <= fShoulder * 2.0f + 4.0f || h <= 4.0f)
      return;
    const float l = box.left();
    const float r = box.right();
    const float t = box.top() + 0.5f;
    const float b = box.bottom();
    const float s = fShoulder;

    typename P::Path curve;
    curve.moveTo(l, b);
    curve.cubicTo(l + s * 0.62f, b, l + s * 0.34f, t, l + s, t);
    curve.lineTo(r - s, t);
    curve.cubicTo(r - s * 0.34f, t, r - s * 0.62f, b, r, b);

    if ((fFill >> 24) != 0) {
      typename P::Path filled = curve;
      filled.close();
      p.fill(filled, fFill, alpha);
    }
    if ((fBorder >> 24) != 0) {
      p.stroke(curve, 1.0f, fBorder, alpha, true);
    }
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
                 bool enabled = true, bool visible = true,
                 std::optional<scene::Border> border = std::nullopt) {
    fSink = sink;
    fAction = std::move(action);
    fEnabled = enabled;
    scene::Spec spec{
        .anchor = scene::anchor::kTopLeft,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .relativeSize = scene::axes::kNone,
        .cornerRadius = radius,
        .background = bg,
        .hoverBackground = enabled ? hover_bg : bg,
        .border = border,
        .visible = visible,
    };
    this->apply(spec);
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

struct text_pill_button : scene::Node {
  nodes::Text fLabel{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, std::optional<request> action,
                 std::string label, float font_size, float x, float y,
                 float width, float height, float radius, colour bg,
                 colour hover_bg, colour fg,
                 std::optional<scene::Border> border = std::nullopt,
                 bool visible = true) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = radius,
                 .background = bg,
                 .hoverBackground = hover_bg,
                 .border = border,
                 .visible = visible});
    fLabel.setText(std::move(label));
    fLabel.setFontSize(font_size);
    fLabel.setColour(fg);
    fLabel.apply({.anchor = scene::anchor::kCentre,
                  .origin = scene::anchor::kCentre,
                  .visible = visible});
  }

  void forEachChild(auto &&f) { f(fLabel); }
};

struct tab_node : scene::Node {
  australis_tab_bg fCurveBg{};
  nodes::Box<> fTopAccent{0u};
  nodes::Box<> fSeparator{0u};
  nodes::Icon fFavicon{icons::globe(), 0u};
  nodes::Text fTitle{"", 12.0f, 0u, false};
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

    if (m.curved_tabs) {
      // Australis: curved trapezoid drawn via fCurveBg (no rectangular background).
      this->apply({.anchor = scene::anchor::kTopLeft,
                   .x = x,
                   .y = y,
                   .width = width,
                   .height = height + 1.0f, // seamlessly covers tab_strip_bottom_border
                   .relativeSize = scene::axes::kNone,
                   .background = 0u,
                   .hoverBackground = 0u,
                   .visible = true});
      fCurveBg.configure(selected ? p.tab_selected_bg : 0u,
                         selected ? p.tab_selected_border : 0u,
                         m.tab_shoulder, width, height + 1.0f, selected);
    } else {
      fCurveBg.configure(0u, 0u, 0.0f, 0.0f, 0.0f, false);
      const colour bg = selected ? p.tab_selected_bg : 0u;
      const colour hover = selected ? p.tab_selected_bg : p.tab_hover_bg;
      scene::Spec tab_spec{
          .anchor = scene::anchor::kTopLeft,
          .x = x,
          .y = y,
          .width = width,
          .height = height + (m.floating_tabs ? 0.0f : (selected ? 1.0f : 0.0f)),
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
    }

    // Photon 2px top accent line on active tab.
    fTopAccent.setColour(p.tab_accent_line);
    fTopAccent.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = 0.0f,
                      .width = width,
                      .height = 2.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = selected && m.tab_top_accent});

    // Vertical tab separator between inactive tabs (Photon & Australis).
    fSeparator.setColour(p.tab_separator);
    fSeparator.apply({.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = m.curved_tabs ? -4.0f : 0.0f,
                      .y = 0.0f,
                      .width = 1.0f,
                      .height = height - 12.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = draw_separator && m.tab_separators});

    const float pad_l = m.curved_tabs ? (m.tab_shoulder + 6.0f) : 10.0f;
    const float pad_r = m.curved_tabs ? (m.tab_shoulder + 4.0f) : 7.0f;

    // Favicon.
    fFavicon.setColour(selected ? p.icon : p.icon_dim);
    fFavicon.apply({.anchor = scene::anchor::kCentreLeft,
                    .origin = scene::anchor::kCentre,
                    .x = pad_l + 7.0f,
                    .y = 0.0f,
                    .width = 14.0f,
                    .height = 14.0f,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});

    // Close button on the right of the tab.
    const float close_size = 20.0f;
    const float close_x = width - close_size - pad_r;
    const float close_y = (height - close_size) * 0.5f;
    const bool show_close = width >= 96.0f || selected;
    fClose.configure(sink, close_tab{one.id}, close_x, close_y, close_size,
                     close_size, m.button_radius, 10.0f, 0u, p.button_hover_bg,
                     selected ? p.icon_dim : p.text_muted, true, show_close);

    // Tab title.
    const float title_left = pad_l + 22.0f;
    const float title_right = show_close ? (close_size + pad_r + 5.0f) : (pad_r + 4.0f);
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
    f(fCurveBg);
    f(fTopAccent);
    f(fSeparator);
    f(fFavicon);
    f(fTitle);
    f(fClose);
  }
};

struct bookmark_node : scene::Node {
  nodes::Icon fIcon{icons::globe(), 0u};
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
                 .x = 13.0f,
                 .y = 0.0f,
                 .width = 13.0f,
                 .height = 13.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fLabel.setText(item.title);
    fLabel.setFontSize(m.font_small);
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 26.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(24.0f, width - 32.0f),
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
                 float x, float y, float width, float height, bool active_badge = false) {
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
    fHint.setColour(active_badge ? p.accent : p.text_muted);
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
  nodes::Box<> fTabStripSep{0u};
  nodes::Box<> fNavBg{0u};
  nodes::Box<> fBookmarksBg{0u};
  nodes::Box<> fChromeSep{0u};

  // TabsToolbar controls (active tab painted last in Australis so shoulders sit on top).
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
  std::shared_ptr<text_sink> fUrlSink = std::make_shared<text_sink>();
  widgets::TextArea<url_submit> fUrlInput{
      widgets::Theme{}, "Search or enter address", url_submit{fUrlSink}};
  chrome_button fPageActionsBtn{icons::more()};
  chrome_button fStarBtn{icons::star(false)};

  // Australis separate Search Bar.
  nodes::Box<> fSearchBox{0u};
  nodes::Icon fSearchGlassIcon{icons::search_glass(), 0u};
  std::shared_ptr<text_sink> fSearchSink = std::make_shared<text_sink>();
  widgets::TextArea<search_submit_cb> fSearchInput{
      widgets::Theme{}, "Search", search_submit_cb{fSearchSink}};

  // Right NavBar controls.
  chrome_button fDownloadsBtn{icons::downloads()};
  chrome_button fSidebarBtn{icons::sidebar(false)};
  chrome_button fMenuBtn{icons::app_menu()};

  // Bookmarks bar items.
  std::vector<std::unique_ptr<bookmark_node>> fBookmarkNodes;

  // Sidebar (when toggled).
  nodes::Box<> fSidebarBg{0u};
  nodes::Box<> fSidebarSep{0u};
  nodes::Text fSidebarHeading{"Sidebar", 14.0f, 0u, true};
  nodes::Text fSidebarSub{"Vertical Tabs & Panels (M4)", 12.0f, 0u, false};

  // BrowserViewport: live Chromium/CEF OSR surface + fallback placeholder card.
  nodes::Box<> fViewportBg{0u};
  browser_viewport fViewport{};
  nodes::Box<> fCardBg{0u};
  nodes::Text fCardBrand{"Progressive Browser", 24.0f, 0u, true};
  nodes::Text fCardTitle{"", 15.0f, 0u, false};
  nodes::Text fCardUrl{"", 13.0f, 0u, false};
  nodes::Text fCardMeta{"", 12.5f, 0u, false};
  nodes::Text fCardEngine{"", 12.0f, 0u, false};

  // Firefox FindBar (Ctrl+F, docked at bottom of viewport).
  nodes::Box<> fFindSep{0u};
  nodes::Box<> fFindBg{0u};
  nodes::Box<> fFindInputBox{0u};
  std::shared_ptr<text_sink> fFindSink = std::make_shared<text_sink>();
  widgets::TextArea<find_submit_cb> fFindInput{
      widgets::Theme{}, "Find in page", find_submit_cb{fFindSink}};
  chrome_button fFindPrevBtn{icons::arrow_up()};
  chrome_button fFindNextBtn{icons::arrow_down()};
  text_pill_button fFindHighlightBtn{};
  text_pill_button fFindCaseBtn{};
  text_pill_button fFindDiacriticsBtn{};
  text_pill_button fFindWholeBtn{};
  nodes::Text fFindStatus{"", 12.0f, 0u, false};
  chrome_button fFindCloseBtn{icons::close_small()};

  // Firefox StatusPanel (bottom-left hovered URL / status pill).
  nodes::Box<> fStatusBox{0u};
  nodes::Text fStatusText{"", 11.5f, 0u, false};

  // AppMenu overlay (native Firefox Proton/Photon/Australis panel with Zoom).
  click_catcher fDismissShade{};
  nodes::Box<> fMenuCard{0u};
  menu_row fMenuNewTab{};
  menu_row fMenuFind{};
  menu_row fMenuBookmarks{};
  nodes::Box<> fMenuSep1{0u};
  nodes::Text fMenuZoomLabel{"Zoom", 13.0f, 0u, false};
  chrome_button fMenuZoomOut{icons::minus()};
  text_pill_button fMenuZoomReset{};
  chrome_button fMenuZoomIn{icons::plus()};
  nodes::Box<> fMenuSep2{0u};
  menu_row fMenuTheme{};
  menu_row fMenuEraProton{};
  menu_row fMenuEraPhoton{};
  menu_row fMenuEraAustralis{};

  requests *fSink = nullptr;
  tab_id fSyncedTab{};
  std::string fSyncedUrl;
  std::size_t fActiveTabSlot = 0;

  browser_window() {
    this->apply({.fill = true});
    fUrlInput.setSingleLine(true);
    fSearchInput.setSingleLine(true);
    fFindInput.setSingleLine(true);
    fCardTitle.setElided(true);
    fCardUrl.setElided(true);
    fStatusText.setElided(true);
  }

  using Node::onKey;
  void onKey(scene::phase::bubble, const scene::key::down &press,
             scene::Reply &reply) {
    handle_shortcut(press, reply);
  }
  void onKey(scene::phase::target, const scene::key::down &press,
             scene::Reply &reply) {
    handle_shortcut(press, reply);
  }

  void handle_shortcut(const scene::key::down &press, scene::Reply &reply) {
    if (!fSink)
      return;
    namespace keys = scene::keys;
    namespace mod = scene::modifier;
    const bool ctrl = press.modifiers.has<mod::control>();
    const bool shift = press.modifiers.has<mod::shift>();
    if (press.key == keys::kEscape) {
      fSink->ask(close_popups{});
      fSink->ask(close_find{});
      reply.handle();
    } else if (ctrl && press.key == keys::kT) {
      fSink->ask(new_tab{});
      reply.handle();
    } else if (ctrl && press.key == keys::kF) {
      fSink->ask(toggle_find{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kB) {
      fSink->ask(toggle_bookmarks_bar{});
      reply.handle();
    } else if (ctrl && press.key == keys::kW) {
      fSink->ask(close_tab{fSyncedTab});
      reply.handle();
    }
  }

  bool sync(const browser_state &state, engine::live_backend *eng, float width,
            float height, requests *sink) {
    fSink = sink;
    const chrome_palette p = palette_of(state.era, state.scheme);
    const chrome_metrics m = metrics_of(state.era, state.density);
    const tab *active = state.current_tab();

    fUrlSink->asked = sink;
    fSearchSink->asked = sink;
    fFindSink->asked = sink;

    // 1. TabsToolbar.
    fFrameBg.setColour(p.frame_bg);
    fFrameBg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = 0.0f,
                    .width = width,
                    .height = m.tab_strip_height,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});

    const bool has_strip_sep = (p.tab_strip_bottom_border >> 24) != 0;
    fTabStripSep.setColour(p.tab_strip_bottom_border);
    fTabStripSep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 0.0f,
                        .y = m.tab_strip_height - 1.0f,
                        .width = width,
                        .height = 1.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = has_strip_sep});

    // CSD window controls on the right of the tab strip.
    const float win_btn_w = 38.0f;
    const float win_btn_h = m.floating_tabs ? 30.0f : (m.tab_strip_height - 2.0f);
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
    const float tab_left_pad = m.floating_tabs ? 8.0f : (m.curved_tabs ? 6.0f : 0.0f);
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

    fActiveTabSlot = 0;
    float tab_x = tab_left_pad;
    for (std::size_t i = 0; i < tab_count; ++i) {
      const tab &one = state.tabs[i];
      const bool selected = (one.id == state.active_tab);
      if (selected)
        fActiveTabSlot = i;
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
    fNewTabBtn.configure(sink, new_tab{},
                         tab_x + (m.curved_tabs ? 12.0f : 4.0f),
                         (m.tab_strip_height - new_tab_btn_size) * 0.5f,
                         new_tab_btn_size, new_tab_btn_size, m.button_radius,
                         13.5f, 0u, p.button_hover_bg, p.icon_dim, true, true);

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
    if (m.keyhole_back) {
      // Classic Firefox Australis circular Back keyhole overlapping the Urlbar edge.
      const float keyhole_size = 32.0f;
      const float keyhole_y = nav_y + (m.navbar_height - keyhole_size) * 0.5f;
      fBackBtn.configure(sink, go_back{}, left_x, keyhole_y, keyhole_size,
                         keyhole_size, keyhole_size * 0.5f, 15.0f, p.keyhole_bg,
                         p.button_hover_bg, can_back ? p.icon : p.icon_disabled,
                         can_back, true,
                         scene::Border{.colour = p.keyhole_border, .width = 1.0f});
      left_x += keyhole_size + 4.0f;
      fForwardBtn.configure(sink, go_forward{}, left_x, btn_y, m.button_size,
                            m.button_size, m.button_radius, 14.0f, 0u,
                            p.button_hover_bg,
                            can_forward ? p.icon : p.icon_disabled,
                            can_forward, true);
      left_x += m.button_size + 6.0f;
      fReloadBtn.configure(sink, reload_tab{}, left_x, btn_y, m.button_size,
                           m.button_size, m.button_radius, 14.0f, 0u,
                           p.button_hover_bg, p.icon, true, true);
      left_x += m.button_size + 8.0f;
    } else {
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
    }

    // Right toolbar buttons (Downloads, Sidebar, AppMenu).
    float right_x = width - 8.0f - m.button_size;
    fMenuBtn.configure(sink, toggle_app_menu{}, right_x, btn_y, m.button_size,
                       m.button_size, m.button_radius, 15.0f,
                       state.app_menu_open ? p.button_hover_bg : 0u,
                       p.button_hover_bg, p.icon, true, true);
    right_x -= m.button_size + btn_gap;
    fSidebarBtn.set_shape(icons::sidebar(state.sidebar_open));
    fSidebarBtn.configure(sink, toggle_sidebar{}, right_x, btn_y, m.button_size,
                          m.button_size, m.button_radius, 15.0f,
                          state.sidebar_open ? p.button_hover_bg : 0u,
                          p.button_hover_bg, p.icon, true, true);
    right_x -= m.button_size + btn_gap;
    fDownloadsBtn.configure(sink, std::nullopt, right_x, btn_y, m.button_size,
                            m.button_size, m.button_radius, 15.0f, 0u,
                            p.button_hover_bg, p.icon_dim, true, true);

    const float urlbar_y = nav_y + (m.navbar_height - m.urlbar_height) * 0.5f;
    const float urlbar_cy = urlbar_y + m.urlbar_height * 0.5f;

    // Optional Australis separate Search Bar beside the Location Bar.
    float urlbar_right_edge = right_x - 10.0f;
    if (m.separate_search_bar && width >= 680.0f) {
      const float search_w = 210.0f;
      const float search_x = right_x - 10.0f - search_w;
      urlbar_right_edge = search_x - 8.0f;
      fSearchBox.setColour(p.urlbar_bg);
      fSearchBox.apply({.anchor = scene::anchor::kTopLeft,
                        .x = search_x,
                        .y = urlbar_y,
                        .width = search_w,
                        .height = m.urlbar_height,
                        .relativeSize = scene::axes::kNone,
                        .cornerRadius = m.urlbar_radius,
                        .border = scene::Border{.colour = p.urlbar_border, .width = 1.0f},
                        .visible = true});
      fSearchGlassIcon.setColour(p.icon_dim);
      fSearchGlassIcon.apply({.anchor = scene::anchor::kTopLeft,
                              .origin = scene::anchor::kCentre,
                              .x = search_x + 14.0f,
                              .y = urlbar_cy,
                              .width = 13.5f,
                              .height = 13.5f,
                              .relativeSize = scene::axes::kNone,
                              .visible = true});
      widgets::Theme search_theme{};
      search_theme.fSurface = p.urlbar_bg;
      search_theme.fText = p.text;
      search_theme.fTextDim = p.text_dim;
      search_theme.fTextFaint = p.text_muted;
      search_theme.fAccent = p.accent;
      search_theme.fFontSize = m.font_url;
      search_theme.fPaddingX = 4.0f;
      fSearchInput.setTheme(search_theme);
      fSearchInput.setFontSize(m.font_url);
      fSearchInput.apply({.anchor = scene::anchor::kTopLeft,
                          .x = search_x + 26.0f,
                          .y = textarea_top_for_center(urlbar_cy, m.font_url),
                          .width = search_w - 32.0f,
                          .relativeSize = scene::axes::kNone,
                          .background = 0u,
                          .visible = true});
    } else {
      fSearchBox.apply({.visible = false});
      fSearchGlassIcon.apply({.visible = false});
      fSearchInput.apply({.visible = false});
    }

    // Unified Firefox Urlbar.
    const float urlbar_x = left_x;
    const float urlbar_w = std::max(180.0f, urlbar_right_edge - urlbar_x);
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

    fShieldIcon.setColour(p.icon_dim);
    fShieldIcon.apply({.anchor = scene::anchor::kTopLeft,
                       .origin = scene::anchor::kCentre,
                       .x = urlbar_x + 15.0f,
                       .y = urlbar_cy,
                       .width = 14.5f,
                       .height = 14.5f,
                       .relativeSize = scene::axes::kNone,
                       .visible = !m.separate_search_bar});
    const float lock_x = m.separate_search_bar ? (urlbar_x + 15.0f) : (urlbar_x + 37.0f);
    const float sep_x = m.separate_search_bar ? (urlbar_x + 29.0f) : (urlbar_x + 51.0f);
    fLockIcon.setColour(p.icon_dim);
    fLockIcon.apply({.anchor = scene::anchor::kTopLeft,
                     .origin = scene::anchor::kCentre,
                     .x = lock_x,
                     .y = urlbar_cy,
                     .width = 14.0f,
                     .height = 14.0f,
                     .relativeSize = scene::axes::kNone,
                     .visible = true});
    fIdentitySep.setColour(p.tab_separator);
    fIdentitySep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = sep_x,
                        .y = urlbar_y + 6.0f,
                        .width = 1.0f,
                        .height = m.urlbar_height - 12.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = true});

    // Urlbar right-side page actions (Photon shows classic '...' next to star).
    const float action_size = m.urlbar_height - 6.0f;
    float action_x = urlbar_x + urlbar_w - action_size - 4.0f;
    const bool bookmarked = active && active->bookmarked;
    fStarBtn.set_shape(icons::star(bookmarked));
    fStarBtn.configure(sink, toggle_bookmark{}, action_x, urlbar_y + 3.0f,
                       action_size, action_size, m.button_radius, 14.0f, 0u,
                       p.button_hover_bg, bookmarked ? p.accent : p.icon_dim,
                       true, true);
    const bool show_photon_dots = (state.era == ui_era::photon);
    if (show_photon_dots) {
      action_x -= action_size + 2.0f;
      fPageActionsBtn.configure(sink, std::nullopt, action_x, urlbar_y + 3.0f,
                                action_size, action_size, m.button_radius,
                                14.0f, 0u, p.button_hover_bg, p.icon_dim, true,
                                true);
    } else {
      fPageActionsBtn.apply({.visible = false});
    }

    // Editable Urlbar TextArea optically centered vertically.
    widgets::Theme url_theme{};
    url_theme.fSurface = p.urlbar_bg;
    url_theme.fText = p.text;
    url_theme.fTextDim = p.text_dim;
    url_theme.fTextFaint = p.text_muted;
    url_theme.fAccent = p.accent;
    url_theme.fCorner = 0.0f;
    url_theme.fFontSize = m.font_url;
    url_theme.fPaddingX = 6.0f;
    fUrlInput.setTheme(url_theme);
    fUrlInput.setFontSize(m.font_url);
    const std::string active_url = active ? active->url : std::string{};
    if (fSyncedTab != state.active_tab || fSyncedUrl != active_url) {
      fUrlInput.setText(active_url);
      fSyncedTab = state.active_tab;
      fSyncedUrl = active_url;
    }
    const float input_x = sep_x + 6.0f;
    const float input_w = std::max(80.0f, action_x - 6.0f - input_x);
    fUrlInput.apply({.anchor = scene::anchor::kTopLeft,
                     .x = input_x,
                     .y = textarea_top_for_center(urlbar_cy, m.font_url),
                     .width = input_w,
                     .relativeSize = scene::axes::kNone,
                     .background = 0u,
                     .visible = true});

    // 3. PersonalToolbar (Bookmarks bar) with measured text widths.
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
        const float text_w = measure_ui_text(bm.title, m.font_small);
        const float bw = std::clamp(text_w + 36.0f, 64.0f, 220.0f);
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
    const float find_h = state.find.open ? (m.findbar_height + 1.0f) : 0.0f;
    const float content_h = std::max(40.0f, height - content_y - find_h);

    // 4. Optional Sidebar.
    const float sidebar_w = state.sidebar_open ? 240.0f : 0.0f;
    fSidebarBg.setColour(p.toolbar_bg);
    fSidebarBg.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = content_y,
                      .width = sidebar_w,
                      .height = height - content_y,
                      .relativeSize = scene::axes::kNone,
                      .visible = state.sidebar_open});
    fSidebarSep.setColour(p.chrome_separator);
    fSidebarSep.apply({.anchor = scene::anchor::kTopLeft,
                       .x = sidebar_w - 1.0f,
                       .y = content_y,
                       .width = 1.0f,
                       .height = height - content_y,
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

    // 5. BrowserViewport (live Chromium/CEF OSR surface with fallback card).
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

    const bool got_new_frame =
        fViewport.sync_frame(eng, state.active_tab, vp_x, content_y, vp_w,
                             content_h);
    const bool show_placeholder = !fViewport.has_frame();

    const float card_w = std::min(620.0f, vp_w - 48.0f);
    const float card_h = 188.0f;
    const float card_x = vp_x + (vp_w - card_w) * 0.5f;
    const float card_y = content_y + std::max(32.0f, (content_h - card_h) * 0.38f);
    fCardBg.setColour(p.viewport_card_bg);
    fCardBg.apply({.anchor = scene::anchor::kTopLeft,
                   .x = card_x,
                   .y = card_y,
                   .width = card_w,
                   .height = card_h,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = m.popup_radius,
                   .border = scene::Border{.colour = p.viewport_card_border, .width = 1.0f},
                   .visible = show_placeholder});

    fCardBrand.setColour(p.text);
    fCardBrand.apply({.anchor = scene::anchor::kTopLeft,
                      .x = card_x + 28.0f,
                      .y = card_y + 24.0f,
                      .visible = show_placeholder});

    fCardTitle.setText(active ? active->title : "No open tab");
    fCardTitle.setColour(p.text_dim);
    fCardTitle.apply({.anchor = scene::anchor::kTopLeft,
                      .x = card_x + 28.0f,
                      .y = card_y + 64.0f,
                      .maxWidth = card_w - 56.0f,
                      .visible = show_placeholder});

    fCardUrl.setText(active_url);
    fCardUrl.setColour(p.accent);
    fCardUrl.apply({.anchor = scene::anchor::kTopLeft,
                    .x = card_x + 28.0f,
                    .y = card_y + 92.0f,
                    .maxWidth = card_w - 56.0f,
                    .visible = show_placeholder});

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
                     .visible = show_placeholder});

    const int zoom = active ? active->zoom_percent : 100;
    std::string engine_line = "Engine: ";
    engine_line += eng ? eng->backend_name() : std::string_view("stub");
    engine_line += "   |   Zoom: ";
    engine_line += std::to_string(zoom) + "%";
    engine_line += "   |   Build: ";
    engine_line += PB_VERSION_STRING;
    fCardEngine.setText(std::move(engine_line));
    fCardEngine.setColour(p.text_muted);
    fCardEngine.apply({.anchor = scene::anchor::kTopLeft,
                       .x = card_x + 28.0f,
                       .y = card_y + 150.0f,
                       .visible = show_placeholder});

    // 6. Firefox FindBar (Ctrl+F, docked at bottom of viewport).
    const float find_top = height - m.findbar_height;
    fFindSep.setColour(p.chrome_separator);
    fFindSep.apply({.anchor = scene::anchor::kTopLeft,
                    .x = vp_x,
                    .y = find_top - 1.0f,
                    .width = vp_w,
                    .height = 1.0f,
                    .relativeSize = scene::axes::kNone,
                    .visible = state.find.open});
    fFindBg.setColour(p.toolbar_bg);
    fFindBg.apply({.anchor = scene::anchor::kTopLeft,
                   .x = vp_x,
                   .y = find_top,
                   .width = vp_w,
                   .height = m.findbar_height,
                   .relativeSize = scene::axes::kNone,
                   .visible = state.find.open});
    if (state.find.open) {
      const float f_cy = find_top + m.findbar_height * 0.5f;
      const float box_h = 26.0f;
      const float box_y = f_cy - box_h * 0.5f;
      float fx = vp_x + 10.0f;
      const float input_box_w = 220.0f;

      fFindInputBox.setColour(p.urlbar_bg);
      fFindInputBox.apply({.anchor = scene::anchor::kTopLeft,
                           .x = fx,
                           .y = box_y,
                           .width = input_box_w,
                           .height = box_h,
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = m.urlbar_radius,
                           .border = scene::Border{.colour = p.urlbar_border, .width = 1.0f},
                           .visible = true});
      widgets::Theme find_theme{};
      find_theme.fSurface = p.urlbar_bg;
      find_theme.fText = p.text;
      find_theme.fTextDim = p.text_dim;
      find_theme.fTextFaint = p.text_muted;
      find_theme.fAccent = p.accent;
      find_theme.fFontSize = 12.5f;
      find_theme.fPaddingX = 6.0f;
      fFindInput.setTheme(find_theme);
      fFindInput.setFontSize(12.5f);
      fFindInput.apply({.anchor = scene::anchor::kTopLeft,
                        .x = fx + 4.0f,
                        .y = textarea_top_for_center(f_cy, 12.5f),
                        .width = input_box_w - 8.0f,
                        .relativeSize = scene::axes::kNone,
                        .background = 0u,
                        .visible = true});
      fx += input_box_w + 4.0f;

      fFindPrevBtn.configure(sink, find_step{false}, fx, box_y, 26.0f, box_h,
                             m.button_radius, 13.0f, 0u, p.button_hover_bg,
                             p.icon_dim, true, true);
      fx += 28.0f;
      fFindNextBtn.configure(sink, find_step{true}, fx, box_y, 26.0f, box_h,
                             m.button_radius, 13.0f, 0u, p.button_hover_bg,
                             p.icon_dim, true, true);
      fx += 34.0f;

      const auto place_chip = [&](text_pill_button &btn, std::string label,
                                  find_option opt, bool checked) {
        const float cw = measure_ui_text(label, 12.0f) + 18.0f;
        btn.configure(sink, toggle_find_opt{opt}, std::move(label), 12.0f, fx,
                      box_y, cw, box_h, m.button_radius,
                      checked ? p.button_checked_bg : 0u, p.button_hover_bg,
                      checked ? p.text : p.text_dim, std::nullopt, true);
        fx += cw + 4.0f;
      };
      place_chip(fFindHighlightBtn, "Highlight All", find_option::highlight_all,
                 state.find.highlight_all);
      place_chip(fFindCaseBtn, "Match Case", find_option::match_case,
                 state.find.match_case);
      place_chip(fFindDiacriticsBtn, "Match Diacritics",
                 find_option::match_diacritics, state.find.match_diacritics);
      place_chip(fFindWholeBtn, "Whole Words", find_option::whole_words,
                 state.find.whole_words);

      std::string find_msg;
      if (state.find.total_matches > 0)
        find_msg = std::to_string(state.find.current_match) + " of " +
                   std::to_string(state.find.total_matches) + " matches";
      else if (!state.find.query.empty())
        find_msg = "Phrase not found";
      fFindStatus.setText(std::move(find_msg));
      fFindStatus.setColour(p.text_muted);
      fFindStatus.apply({.anchor = scene::anchor::kTopLeft,
                         .origin = scene::anchor::kCentreLeft,
                         .x = fx + 8.0f,
                         .y = f_cy,
                         .visible = true});

      fFindCloseBtn.configure(sink, close_find{}, width - 34.0f, box_y, 26.0f,
                              box_h, m.button_radius, 10.0f, 0u,
                              p.button_hover_bg, p.icon_dim, true, true);
    } else {
      fFindInputBox.apply({.visible = false});
      fFindInput.apply({.visible = false});
      fFindPrevBtn.apply({.visible = false});
      fFindNextBtn.apply({.visible = false});
      fFindHighlightBtn.apply({.visible = false});
      fFindCaseBtn.apply({.visible = false});
      fFindDiacriticsBtn.apply({.visible = false});
      fFindWholeBtn.apply({.visible = false});
      fFindStatus.apply({.visible = false});
      fFindCloseBtn.apply({.visible = false});
    }

    // 7. Firefox StatusPanel (bottom-left above FindBar when open).
    const bool has_status = !state.status_text.empty() && !state.find.open;
    const float status_h = 22.0f;
    const float status_w =
        std::min(vp_w * 0.65f,
                 std::max(180.0f, measure_ui_text(state.status_text, 11.5f) + 20.0f));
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

    // 8. Native Firefox AppMenu overlay (with inline Zoom controls + 3 Eras).
    fDismissShade.configure(sink, close_popups{}, width, height,
                            state.app_menu_open);
    const float menu_w = 280.0f;
    const float row_h = 32.0f;
    const float menu_h = row_h * 8.0f + 34.0f;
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
      fMenuFind.configure(sink, p, m, "Find in Page", "Ctrl+F", toggle_find{},
                          rx, ry, rw, row_h);
      ry += row_h;
      fMenuBookmarks.configure(
          sink, p, m,
          state.show_bookmarks_bar ? "Hide Bookmarks Toolbar"
                                   : "Show Bookmarks Toolbar",
          "Ctrl+Shift+B", toggle_bookmarks_bar{}, rx, ry, rw, row_h);
      ry += row_h + 4.0f;

      fMenuSep1.setColour(p.popup_separator);
      fMenuSep1.apply({.anchor = scene::anchor::kTopLeft,
                       .x = menu_x + 1.0f,
                       .y = ry,
                       .width = menu_w - 2.0f,
                       .height = 1.0f,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});
      ry += 5.0f;

      // Firefox AppMenu inline Zoom bar: Zoom  [-]  100%  [+]
      const float zoom_cy = ry + row_h * 0.5f;
      fMenuZoomLabel.setColour(p.text);
      fMenuZoomLabel.apply({.anchor = scene::anchor::kTopLeft,
                            .origin = scene::anchor::kCentreLeft,
                            .x = rx + 12.0f,
                            .y = zoom_cy,
                            .visible = true});
      const float zb_h = 26.0f;
      const float zb_y = zoom_cy - zb_h * 0.5f;
      const float plus_x = menu_x + menu_w - 14.0f - 28.0f;
      const float pct_x = plus_x - 52.0f - 4.0f;
      const float minus_x = pct_x - 28.0f - 4.0f;
      fMenuZoomOut.configure(sink, zoom_change{-10}, minus_x, zb_y, 28.0f, zb_h,
                             m.button_radius, 12.0f, p.toolbar_bg,
                             p.popup_hover, p.icon, true, true);
      fMenuZoomReset.configure(sink, zoom_change{0},
                               std::to_string(zoom) + "%", 12.5f, pct_x, zb_y,
                               52.0f, zb_h, m.button_radius, 0u, p.popup_hover,
                               p.text, std::nullopt, true);
      fMenuZoomIn.configure(sink, zoom_change{+10}, plus_x, zb_y, 28.0f, zb_h,
                            m.button_radius, 12.0f, p.toolbar_bg,
                            p.popup_hover, p.icon, true, true);
      ry += row_h + 4.0f;

      fMenuSep2.setColour(p.popup_separator);
      fMenuSep2.apply({.anchor = scene::anchor::kTopLeft,
                       .x = menu_x + 1.0f,
                       .y = ry,
                       .width = menu_w - 2.0f,
                       .height = 1.0f,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});
      ry += 5.0f;

      fMenuTheme.configure(sink, p, m,
                           state.scheme == color_scheme::dark
                               ? "Theme: Dark  ->  Light"
                               : "Theme: Light  ->  Dark",
                           "", toggle_scheme{}, rx, ry, rw, row_h);
      ry += row_h;
      fMenuEraProton.configure(sink, p, m, "UI Era: Proton (136+)",
                               state.era == ui_era::proton ? "Active" : "",
                               set_era{ui_era::proton}, rx, ry, rw, row_h,
                               state.era == ui_era::proton);
      ry += row_h;
      fMenuEraPhoton.configure(sink, p, m, "UI Era: Photon (57-88)",
                               state.era == ui_era::photon ? "Active" : "",
                               set_era{ui_era::photon}, rx, ry, rw, row_h,
                               state.era == ui_era::photon);
      ry += row_h;
      fMenuEraAustralis.configure(sink, p, m, "UI Era: Australis (29-56)",
                                  state.era == ui_era::australis ? "Active" : "",
                                  set_era{ui_era::australis}, rx, ry, rw, row_h,
                                  state.era == ui_era::australis);
    } else {
      fMenuNewTab.apply({.visible = false});
      fMenuFind.apply({.visible = false});
      fMenuBookmarks.apply({.visible = false});
      fMenuSep1.apply({.visible = false});
      fMenuZoomLabel.apply({.visible = false});
      fMenuZoomOut.apply({.visible = false});
      fMenuZoomReset.apply({.visible = false});
      fMenuZoomIn.apply({.visible = false});
      fMenuSep2.apply({.visible = false});
      fMenuTheme.apply({.visible = false});
      fMenuEraProton.apply({.visible = false});
      fMenuEraPhoton.apply({.visible = false});
      fMenuEraAustralis.apply({.visible = false});
    }
    return got_new_frame;
  }

  void forEachChild(auto &&f) {
    f(fFrameBg);
    f(fTabStripSep);
    // Paint inactive tabs first, active tab on top so Australis shoulders
    // and Photon/Proton selected chrome overlap adjacent separators cleanly.
    for (std::size_t i = 0; i < fTabs.size(); ++i)
      if (i != fActiveTabSlot)
        f(*fTabs[i]);
    if (fActiveTabSlot < fTabs.size())
      f(*fTabs[fActiveTabSlot]);
    f(fNewTabBtn);
    f(fWinMinBtn);
    f(fWinMaxBtn);
    f(fWinCloseBtn);

    f(fNavBg);
    f(fUrlbarBox);
    f(fShieldIcon);
    f(fLockIcon);
    f(fIdentitySep);
    f(fUrlInput);
    f(fPageActionsBtn);
    f(fStarBtn);
    f(fSearchBox);
    f(fSearchGlassIcon);
    f(fSearchInput);
    f(fBackBtn);
    f(fForwardBtn);
    f(fReloadBtn);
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
    f(fViewport);
    f(fCardBg);
    f(fCardBrand);
    f(fCardTitle);
    f(fCardUrl);
    f(fCardMeta);
    f(fCardEngine);

    f(fFindSep);
    f(fFindBg);
    f(fFindInputBox);
    f(fFindInput);
    f(fFindPrevBtn);
    f(fFindNextBtn);
    f(fFindHighlightBtn);
    f(fFindCaseBtn);
    f(fFindDiacriticsBtn);
    f(fFindWholeBtn);
    f(fFindStatus);
    f(fFindCloseBtn);

    f(fStatusBox);
    f(fStatusText);

    f(fDismissShade);
    f(fMenuCard);
    f(fMenuNewTab);
    f(fMenuFind);
    f(fMenuBookmarks);
    f(fMenuSep1);
    f(fMenuZoomLabel);
    f(fMenuZoomOut);
    f(fMenuZoomReset);
    f(fMenuZoomIn);
    f(fMenuSep2);
    f(fMenuTheme);
    f(fMenuEraProton);
    f(fMenuEraPhoton);
    f(fMenuEraAustralis);
  }
};

} // namespace pb::ui
