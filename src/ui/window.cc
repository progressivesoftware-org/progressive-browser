// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:window: native multi-era Firefox desktop window chrome (Proton, Nova,
// Photon, and Australis) with Vertical Tabs, revamped Sidebar, live Chromium
// favicons, Megabar URL bar, Tab Hover Preview, and native Context Menus.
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

[[nodiscard]] inline bool contains_ci(std::string_view haystack,
                                      std::string_view needle) noexcept {
  if (needle.empty())
    return true;
  if (needle.size() > haystack.size())
    return false;
  for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (std::size_t j = 0; j < needle.size(); ++j) {
      unsigned char a = static_cast<unsigned char>(haystack[i + j]);
      unsigned char b = static_cast<unsigned char>(needle[j]);
      if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
      if (a != b) {
        match = false;
        break;
      }
    }
    if (match)
      return true;
  }
  return false;
}

// TextArea draws single-line text at y = box.top + 6 + fontSize (kPadY = 6).
// Aligning the optical glyph center (baseline - 0.36 * fontSize) to center_y
// keeps text vertically centered across Normal, Compact, Photon, Australis, and Nova.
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

  void configure(requests *sink, std::optional<request> action, float x,
                 float y, float width, float height, bool shown) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = shown});
  }

  void forEachChild(auto &&) {}
};

// Renders either a live decoded Chromium favicon bitmap or Firefox's globe icon.
struct favicon_view : scene::Node {
  nodes::Icon fFallback{icons::globe(), 0u};
  skia::Sp<skia::SkImage> fImage;

  void configure(skia::Sp<skia::SkImage> image, colour fallback_colour,
                 scene::Anchor anchor, scene::Anchor origin, float x, float y,
                 float size, bool visible) {
    if (fImage.get() != image.get()) {
      fImage = std::move(image);
      this->markDamaged();
    }
    this->apply({.anchor = anchor,
                 .origin = origin,
                 .x = x,
                 .y = y,
                 .width = size,
                 .height = size,
                 .relativeSize = scene::axes::kNone,
                 .visible = visible});
    fFallback.setColour(fallback_colour);
    fFallback.apply({.anchor = scene::anchor::kCentre,
                     .origin = scene::anchor::kCentre,
                     .width = size,
                     .height = size,
                     .relativeSize = scene::axes::kNone,
                     .visible = visible && (fImage == nullptr)});
  }

  template <class P> void drawSelf(P &p, float alpha) {
    if (fImage)
      p.image(fImage.get(), fState.fBounds, alpha);
  }

  void forEachChild(auto &&f) { f(fFallback); }
};

// Firefox-style unfocused Urlbar text with dimmed scheme/path and bright host.
struct url_display : scene::Node {
  std::string fUrl;
  float fFontSize = 13.5f;
  colour fHostColour = 0xFFFFFFFFu;
  colour fMutedColour = 0xFF8F8F9Du;
  requests *fSink = nullptr;

  url_display() { this->fState.setCursor(scene::cursor::text{}); }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink)
      fSink->ask(open_urlbar{});
    return true;
  }

  void configure(requests *sink, std::string url, float font_size,
                 colour host_colour, colour muted_colour, float x, float y,
                 float width, float height, bool visible) {
    fSink = sink;
    if (fUrl != url || fFontSize != font_size || fHostColour != host_colour ||
        fMutedColour != muted_colour) {
      fUrl = std::move(url);
      fFontSize = font_size;
      fHostColour = host_colour;
      fMutedColour = muted_colour;
      this->markDamaged();
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = visible});
  }

  template <class P> void drawSelf(P &p, float alpha) {
    const skia::SkRect &box = fState.fBounds;
    if (box.width() <= 4.0f || box.height() <= 4.0f)
      return;
    p.save();
    p.clipRect(box);
    const float baseline = box.centerY() + fFontSize * 0.35f;
    float x = box.left() + 6.0f;
    if (fUrl.empty()) {
      p.text("Search or enter address", x, baseline, fFontSize, fMutedColour,
             alpha);
    } else {
      const url_parts parts = split_url_domain(fUrl);
      if (!parts.prefix.empty()) {
        const std::string pre(parts.prefix);
        p.text(pre, x, baseline, fFontSize, fMutedColour, alpha);
        x += measure_ui_text(pre, fFontSize);
      }
      if (!parts.host.empty()) {
        const std::string host(parts.host);
        p.text(host, x, baseline, fFontSize, fHostColour, alpha);
        x += measure_ui_text(host, fFontSize);
      }
      if (!parts.suffix.empty()) {
        const std::string suf(parts.suffix);
        p.text(suf, x, baseline, fFontSize, fMutedColour, alpha);
      }
    }
    p.restore();
  }

  void forEachChild(auto &&) {}
};

// Live Chromium/CEF off-screen rendering viewport node inside the skiff scene.
struct browser_viewport : scene::Node {
  engine::live_backend *fEngine = nullptr;
  tab_id fTab{};
  std::uint64_t fUploadedRev = 0;
  skia::Sp<skia::SkImage> fFrame;
  std::vector<std::uint8_t> fScratch;
  bool fCanConsumeEscape = true;
  bool fDragging = false;
  std::chrono::steady_clock::time_point fLastClickTime{};
  int fLastClickX = 0;
  int fLastClickY = 0;
  int fLastClickBtn = 0;
  int fClickCount = 1;

  [[nodiscard]] bool has_frame() const noexcept { return fFrame != nullptr; }

  [[nodiscard]] bool acceptsInput() const {
    return fEngine != nullptr && fEngine->is_live();
  }
  [[nodiscard]] bool focusable() const { return acceptsInput(); }
  [[nodiscard]] bool takesFocusOnPress() const { return acceptsInput(); }
  // Reporting text_box semantics instructs skiff-framework to enable SDL3
  // text input (UTF-8 / IME) whenever the user clicks into a live web page.
  [[nodiscard]] scene::Semantics semantics() const {
    return scene::Semantics{.fRole = scene::semantic_role::text_box{}};
  }

  static scene::Cursor cursor_for_engine(int cursor_type) noexcept {
    switch (cursor_type) {
    case 1: // PB_CURSOR_POINTER
      return scene::cursor::hand{};
    case 2: // PB_CURSOR_TEXT
      return scene::cursor::text{};
    case 7: // PB_CURSOR_EW_RESIZE
      return scene::cursor::resize_horizontal{};
    case 8: // PB_CURSOR_NS_RESIZE
      return scene::cursor::resize_vertical{};
    default:
      return scene::cursor::arrow{};
    }
  }

  bool sync_frame(engine::live_backend *eng, tab_id active, int cursor_type,
                  bool can_consume_escape, float x, float y, float width,
                  float height) {
    fEngine = eng;
    fCanConsumeEscape = can_consume_escape;
    this->fState.setCursor(cursor_for_engine(cursor_type));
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
    const auto now = std::chrono::steady_clock::now();
    const bool consecutive =
        at.button == fLastClickBtn &&
        (now - fLastClickTime) <= std::chrono::milliseconds(450) &&
        std::abs(lx - fLastClickX) <= 6 && std::abs(ly - fLastClickY) <= 6;
    fClickCount = consecutive ? std::min(3, fClickCount + 1) : 1;
    fLastClickTime = now;
    fLastClickX = lx;
    fLastClickY = ly;
    fLastClickBtn = at.button;
    if (at.button == 1) {
      fDragging = true;
      reply.capturePointer();
    }
    fEngine->mouse_button(fTab, lx, ly, at.button, false, fClickCount);
    reply.requestFocus();
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::up &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    if (at.button == 1 && fDragging) {
      fDragging = false;
      reply.releasePointer();
    }
    fEngine->mouse_button(fTab, lx, ly, at.button, true, fClickCount);
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::cancel &,
                 scene::PointerReply &reply) {
    if (fDragging) {
      fDragging = false;
      reply.releasePointer();
      if (fEngine && fEngine->is_live())
        fEngine->mouse_button(fTab, fLastClickX, fLastClickY, 1, true, 1);
      reply.handle();
    }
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
    namespace mod = scene::modifier;
    const bool shift = press.modifiers.has<mod::shift>();
    const bool ctrl = press.modifiers.has<mod::control>();
    const bool alt = press.modifiers.has<mod::alt>();
    const bool super = press.modifiers.has<mod::super>();

    // Allow Firefox browser chrome shortcuts to bubble up to browser_window.
    if (press.key == keys::kEscape && !fCanConsumeEscape)
      return;
    if (ctrl && shift && (press.key == keys::kT || press.key == keys::kB ||
                          press.key == keys::kTab))
      return;
    if (ctrl && !alt && !shift &&
        (press.key == keys::kT || press.key == keys::kW ||
         press.key == keys::kL || press.key == keys::kR ||
         press.key == keys::kF || press.key == keys::kJ ||
         press.key == keys::kTab ||
         (press.key.code >= keys::k0.code && press.key.code <= keys::k9.code)))
      return;
    if (alt && !ctrl && (press.key == keys::kLeft || press.key == keys::kRight))
      return;

    // Route standard page clipboard & select-all directly through CEF frame ops.
    if (ctrl && !alt && !shift) {
      if (press.key == keys::kC) {
        fEngine->copy(fTab);
        reply.handle();
        return;
      }
      if (press.key == keys::kV) {
        fEngine->paste(fTab);
        reply.handle();
        return;
      }
      if (press.key == keys::kA) {
        fEngine->select_all(fTab);
        reply.handle();
        return;
      }
    }

    const std::uint32_t cef_mods =
        (shift ? (1u << 1) : 0u) | (ctrl ? (1u << 2) : 0u) |
        (alt ? (1u << 3) : 0u) | (super ? (1u << 7) : 0u);

    int vk = 0;
    if (press.key == keys::kEnter) vk = 0x0D;
    else if (press.key == keys::kBackspace) vk = 0x08;
    else if (press.key == keys::kTab) vk = 0x09;
    else if (press.key == keys::kSpace) vk = 0x20;
    else if (press.key == keys::kEscape) vk = 0x1B;
    else if (press.key == keys::kPageUp) vk = 0x21;
    else if (press.key == keys::kPageDown) vk = 0x22;
    else if (press.key == keys::kEnd) vk = 0x23;
    else if (press.key == keys::kHome) vk = 0x24;
    else if (press.key == keys::kLeft) vk = 0x25;
    else if (press.key == keys::kUp) vk = 0x26;
    else if (press.key == keys::kRight) vk = 0x27;
    else if (press.key == keys::kDown) vk = 0x28;
    else if (press.key == keys::kDelete) vk = 0x2E;
    else if (press.key == keys::kPeriod && (ctrl || alt || super)) vk = 0xBE;
    else if ((ctrl || alt || super) &&
             press.key.code >= keys::kA.code && press.key.code <= keys::kZ.code)
      vk = 'A' + static_cast<int>(press.key.code - keys::kA.code);
    else if ((ctrl || alt || super) &&
             press.key.code >= keys::k0.code && press.key.code <= keys::k9.code)
      vk = '0' + static_cast<int>(press.key.code - keys::k0.code);

    if (vk != 0) {
      fEngine->key(fTab, vk, cef_mods, true);
      fEngine->key(fTab, vk, cef_mods, false);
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
  nodes::Box<> fContainerLine{0u};
  nodes::Box<> fSeparator{0u};
  nodes::Box<> fPinDot{0u};
  favicon_view fFavicon{};
  nodes::Text fTitle{"", 12.0f, 0u, false};
  chrome_button fClose{icons::close_small()};

  requests *fSink = nullptr;
  tab_id fId{};
  bool fDragging = false;
  bool fDidDrag = false;
  float fDragAnchorX = 0.0f;

  tab_node() { fTitle.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::down &at,
                 scene::PointerReply &reply) {
    if (!fSink)
      return;
    if (at.button == 2) {
      fSink->ask(close_tab{fId});
      reply.handle();
      return;
    }
    if (at.button == 3) {
      fSink->ask(open_tab_context_menu{fId, at.x, at.y});
      reply.handle();
      return;
    }
    if (at.button == 1) {
      fDragging = true;
      fDidDrag = false;
      fDragAnchorX = at.x;
      reply.capturePointer();
      reply.handle();
    }
  }

  void onPointer(scene::phase::target, const scene::pointer::move &at,
                 scene::PointerReply &reply) {
    if (!fDragging || !fSink)
      return;
    const float step = std::max(28.0f, fState.fBounds.width() * 0.55f);
    const float dx = at.x - fDragAnchorX;
    if (std::fabs(dx) >= step) {
      fSink->ask(move_tab{fId, dx > 0.0f ? +1 : -1});
      fDragAnchorX = at.x;
      fDidDrag = true;
    }
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::up &at,
                 scene::PointerReply &reply) {
    if (at.button == 1 && fDragging) {
      const bool was_drag = fDidDrag;
      fDragging = false;
      fDidDrag = false;
      reply.releasePointer();
      if (!was_drag && fSink)
        fSink->ask(select_tab{fId});
      reply.handle();
    }
  }

  void onPointer(scene::phase::target, const scene::pointer::cancel &,
                 scene::PointerReply &reply) {
    if (fDragging) {
      fDragging = false;
      fDidDrag = false;
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, const tab &one,
                 skia::Sp<skia::SkImage> favicon, bool selected,
                 bool draw_separator, float x, float y, float width,
                 float height) {
    fSink = sink;
    fId = one.id;
    const bool pinned = one.pinned;

    if (m.curved_tabs && !pinned) {
      this->apply({.anchor = scene::anchor::kTopLeft,
                   .x = x,
                   .y = y,
                   .width = width,
                   .height = height + 1.0f,
                   .relativeSize = scene::axes::kNone,
                   .background = 0u,
                   .hoverBackground = 0u,
                   .visible = true});
      fCurveBg.configure(selected ? p.tab_selected_bg : 0u,
                         selected ? p.tab_selected_border : 0u, m.tab_shoulder,
                         width, height + 1.0f, selected);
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
          .cornerRadius = pinned ? std::max(m.tab_radius, 4.0f) : m.tab_radius,
          .background = bg,
          .hoverBackground = hover,
          .visible = true,
      };
      if (selected && (m.floating_tabs || pinned)) {
        if ((p.tab_selected_border >> 24) != 0)
          tab_spec.border =
              scene::Border{.colour = p.tab_selected_border, .width = 1.0f};
        if ((p.tab_selected_shadow >> 24) != 0)
          tab_spec.shadow =
              scene::Shadow{.colour = p.tab_selected_shadow, .offsetY = 1.0f};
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

    // Firefox Multi-Account Container indicator stripe (--tab-context-line).
    const colour c_col = container_colour(one.container);
    const bool has_container = (c_col >> 24) != 0;
    const float c_inset = m.curved_tabs ? (m.tab_shoulder + 2.0f) : 6.0f;
    fContainerLine.setColour(c_col);
    fContainerLine.apply(
        {.anchor = scene::anchor::kBottomLeft,
         .origin = scene::anchor::kBottomLeft,
         .x = c_inset,
         .y = -2.0f,
         .width = std::max(12.0f, width - c_inset * 2.0f),
         .height = 2.0f,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = 1.0f,
         .visible = has_container && !pinned});

    // Subtle pinned tab indicator dot at bottom center.
    fPinDot.setColour(selected ? p.accent : p.text_muted);
    fPinDot.apply({.anchor = scene::anchor::kBottomCentre,
                   .origin = scene::anchor::kBottomCentre,
                   .x = 0.0f,
                   .y = -3.0f,
                   .width = 10.0f,
                   .height = 2.0f,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = 1.0f,
                   .visible = pinned});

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

    if (pinned) {
      fFavicon.configure(std::move(favicon), selected ? p.icon : p.icon_dim,
                         scene::anchor::kCentre, scene::anchor::kCentre, 0.0f,
                         -1.0f, 16.0f, true);
      fClose.apply({.visible = false});
      fTitle.apply({.visible = false});
      return;
    }

    const float pad_l = m.curved_tabs ? (m.tab_shoulder + 6.0f) : 10.0f;
    const float pad_r = m.curved_tabs ? (m.tab_shoulder + 4.0f) : 7.0f;

    fFavicon.configure(std::move(favicon), selected ? p.icon : p.icon_dim,
                       scene::anchor::kCentreLeft, scene::anchor::kCentre,
                       pad_l + 7.5f, 0.0f, 15.0f, true);

    const float close_size = 20.0f;
    const float close_x = width - close_size - pad_r;
    const float close_y = (height - close_size) * 0.5f;
    const bool show_close = width >= 96.0f || selected;
    fClose.configure(sink, close_tab{one.id}, close_x, close_y, close_size,
                     close_size, m.button_radius, 10.0f, 0u, p.button_hover_bg,
                     selected ? p.icon_dim : p.text_muted, true, show_close);

    const float title_left = pad_l + 23.0f;
    const float title_right =
        show_close ? (close_size + pad_r + 5.0f) : (pad_r + 4.0f);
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
    f(fContainerLine);
    f(fSeparator);
    f(fPinDot);
    f(fFavicon);
    f(fTitle);
    f(fClose);
  }
};

// Vertical tab row inside Firefox 136+ Revamped Sidebar (expanded or icon rail).
struct vertical_tab_node : scene::Node {
  favicon_view fFavicon{};
  nodes::Text fTitle{"", 12.5f, 0u, false};
  chrome_button fClose{icons::close_small()};
  nodes::Box<> fActiveBar{0u};

  requests *fSink = nullptr;
  tab_id fId{};

  vertical_tab_node() { fTitle.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::down &at,
                 scene::PointerReply &reply) {
    if (!fSink)
      return;
    if (at.button == 2) {
      fSink->ask(close_tab{fId});
      reply.handle();
      return;
    }
    if (at.button == 3) {
      fSink->ask(open_tab_context_menu{fId, at.x, at.y});
      reply.handle();
      return;
    }
    if (at.button == 1) {
      fSink->ask(select_tab{fId});
      reply.handle();
    }
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, const tab &one,
                 skia::Sp<skia::SkImage> favicon, bool selected, bool expanded,
                 bool pinned_tile, float x, float y, float width,
                 float height) {
    fSink = sink;
    fId = one.id;
    scene::Spec spec{
        .anchor = scene::anchor::kTopLeft,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .relativeSize = scene::axes::kNone,
        .cornerRadius = std::max(m.tab_radius, 6.0f),
        .background = selected ? p.tab_selected_bg : 0u,
        .hoverBackground = selected ? p.tab_selected_bg : p.tab_hover_bg,
        .visible = true,
    };
    if (selected && (p.tab_selected_border >> 24) != 0)
      spec.border =
          scene::Border{.colour = p.tab_selected_border, .width = 1.0f};
    this->apply(spec);

    const colour c_col = container_colour(one.container);
    const bool has_container = (c_col >> 24) != 0;
    fActiveBar.setColour(has_container ? c_col : p.accent);
    fActiveBar.apply({.anchor = scene::anchor::kCentreLeft,
                      .origin = scene::anchor::kCentreLeft,
                      .x = 2.0f,
                      .y = 0.0f,
                      .width = 3.0f,
                      .height = height - 12.0f,
                      .relativeSize = scene::axes::kNone,
                      .cornerRadius = 1.5f,
                      .visible = (selected || has_container) && !pinned_tile});

    if (!expanded || pinned_tile) {
      fFavicon.configure(std::move(favicon), selected ? p.icon : p.icon_dim,
                         scene::anchor::kCentre, scene::anchor::kCentre, 0.0f,
                         0.0f, 16.0f, true);
      fTitle.apply({.visible = false});
      fClose.apply({.visible = false});
      return;
    }

    fFavicon.configure(std::move(favicon), selected ? p.icon : p.icon_dim,
                       scene::anchor::kCentreLeft, scene::anchor::kCentre,
                       18.0f, 0.0f, 16.0f, true);

    const float close_size = 20.0f;
    fClose.configure(sink, close_tab{one.id}, width - close_size - 6.0f,
                     (height - close_size) * 0.5f, close_size, close_size,
                     m.button_radius, 10.0f, 0u, p.button_hover_bg,
                     selected ? p.icon_dim : p.text_muted, true, true);

    fTitle.setText(one.title.empty() ? "New Tab" : one.title);
    fTitle.setFontSize(12.5f);
    fTitle.setColour(selected ? p.text : p.text_dim);
    fTitle.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 34.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(24.0f, width - 66.0f),
                  .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fActiveBar);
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

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, const bookmark_item &item, float x,
                 float y, float width, float height) {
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
  bool fEnabled = true;

  [[nodiscard]] bool acceptsInput() const { return fEnabled && fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const {
    return fEnabled && fAction.has_value();
  }
  [[nodiscard]] bool onClick(float, float) {
    if (fEnabled && fSink && fAction)
      fSink->ask(*fAction);
    return fEnabled;
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, std::string label, std::string hint,
                 std::optional<request> action, float x, float y, float width,
                 float height, bool active_badge = false, bool enabled = true) {
    fSink = sink;
    fAction = std::move(action);
    fEnabled = enabled;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = 0u,
                 .hoverBackground = enabled ? p.popup_hover : 0u,
                 .visible = true});
    fLabel.setText(std::move(label));
    fLabel.setFontSize(m.font_ui);
    fLabel.setColour(enabled ? p.text : p.icon_disabled);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 12.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(60.0f, width - 86.0f),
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

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fLabel);
    f(fHint);
  }
};

struct megabar_row : scene::Node {
  nodes::Icon fIcon{icons::search_glass(), 0u};
  nodes::Text fPrimary{"", 13.0f, 0u, false};
  nodes::Text fSecondary{"", 12.0f, 0u, false};
  nodes::Text fBadge{"", 11.5f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  megabar_row() {
    fPrimary.setElided(true);
    fSecondary.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, nodes::IconShape icon,
                 colour icon_colour, std::string primary, std::string secondary,
                 std::string badge, bool highlight_row,
                 std::optional<request> action, float x, float y, float width,
                 float height) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = highlight_row ? p.popup_hover : 0u,
                 .hoverBackground = p.popup_hover,
                 .visible = true});
    fIcon.setShape(std::move(icon));
    fIcon.setColour(icon_colour);
    fIcon.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentre,
                 .x = 18.0f,
                 .y = 0.0f,
                 .width = 14.0f,
                 .height = 14.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});

    const float badge_w =
        badge.empty() ? 0.0f : (measure_ui_text(badge, 11.5f) + 18.0f);
    const float prim_w =
        std::min(width * 0.45f, measure_ui_text(primary, 13.0f) + 8.0f);
    fPrimary.setText(std::move(primary));
    fPrimary.setFontSize(13.0f);
    fPrimary.setColour(p.text);
    fPrimary.apply({.anchor = scene::anchor::kCentreLeft,
                    .origin = scene::anchor::kCentreLeft,
                    .x = 34.0f,
                    .y = 0.0f,
                    .maxWidth = prim_w,
                    .visible = true});

    const float sec_x = 34.0f + prim_w + 8.0f;
    const float sec_max = std::max(0.0f, width - sec_x - badge_w - 12.0f);
    fSecondary.setText(std::move(secondary));
    fSecondary.setFontSize(12.0f);
    fSecondary.setColour(p.accent);
    fSecondary.apply({.anchor = scene::anchor::kCentreLeft,
                      .origin = scene::anchor::kCentreLeft,
                      .x = sec_x,
                      .y = 0.0f,
                      .maxWidth = sec_max,
                      .visible = sec_max >= 36.0f});

    fBadge.setText(std::move(badge));
    fBadge.setFontSize(11.5f);
    fBadge.setColour(p.text_muted);
    fBadge.apply({.anchor = scene::anchor::kCentreRight,
                  .origin = scene::anchor::kCentreRight,
                  .x = -12.0f,
                  .y = 0.0f,
                  .visible = badge_w > 0.0f});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIcon);
    f(fPrimary);
    f(fSecondary);
    f(fBadge);
  }
};

struct sidebar_list_row : scene::Node {
  nodes::Icon fIcon{icons::globe(), 0u};
  nodes::Text fTitle{"", 12.5f, 0u, false};
  nodes::Text fSub{"", 11.0f, 0u, false};
  requests *fSink = nullptr;
  std::string fUrl;

  sidebar_list_row() {
    fTitle.setElided(true);
    fSub.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return !fUrl.empty(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return !fUrl.empty(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && !fUrl.empty())
      fSink->ask(navigate{fUrl});
    return true;
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, std::string title, std::string url,
                 float x, float y, float width, float height) {
    fSink = sink;
    fUrl = url;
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
                 .x = 14.0f,
                 .y = 0.0f,
                 .width = 13.0f,
                 .height = 13.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fTitle.setText(std::move(title));
    fTitle.setFontSize(12.5f);
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 28.0f,
                  .y = 4.0f,
                  .maxWidth = std::max(30.0f, width - 36.0f),
                  .visible = true});
    const url_parts parts = split_url_domain(fUrl);
    fSub.setText(parts.host.empty() ? fUrl : std::string(parts.host));
    fSub.setFontSize(11.0f);
    fSub.setColour(p.text_muted);
    fSub.apply({.anchor = scene::anchor::kTopLeft,
                .x = 28.0f,
                .y = 20.0f,
                .maxWidth = std::max(30.0f, width - 36.0f),
                .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIcon);
    f(fTitle);
    f(fSub);
  }
};

struct cached_favicon {
  std::uint64_t rev = 0;
  skia::Sp<skia::SkImage> image;
};

struct pref_toggle_row : scene::Node {
  nodes::Text fTitle{"", 13.0f, 0u, false};
  nodes::Text fDesc{"", 11.5f, 0u, false};
  text_pill_button fToggle{};

  pref_toggle_row() {
    fTitle.setElided(true);
    fDesc.setElided(true);
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, std::string title, std::string desc,
                 bool checked, request action, float x, float y, float width,
                 float height) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = p.viewport_card_bg,
                 .border = scene::Border{.colour = p.viewport_card_border,
                                         .width = 1.0f},
                 .visible = true});
    fTitle.setText(std::move(title));
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 14.0f,
                  .y = 9.0f,
                  .maxWidth = std::max(80.0f, width - 110.0f),
                  .visible = true});
    fDesc.setText(std::move(desc));
    fDesc.setColour(p.text_muted);
    fDesc.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 14.0f,
                 .y = 28.0f,
                 .maxWidth = std::max(80.0f, width - 110.0f),
                 .visible = true});
    fToggle.configure(
        sink, std::move(action), checked ? "On" : "Off", 12.0f, width - 74.0f,
        (height - 28.0f) * 0.5f, 60.0f, 28.0f, m.button_radius,
        checked ? p.accent : p.button_hover_bg,
        checked ? p.accent : p.button_checked_bg,
        checked ? 0xFF0C0C0Du : p.text, std::nullopt, true);
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fTitle);
    f(fDesc);
    f(fToggle);
  }
};

struct config_pref_row : scene::Node {
  nodes::Text fKey{"", 12.5f, 0u, false};
  nodes::Text fValue{"", 12.5f, 0u, true};
  text_pill_button fBtn{};

  config_pref_row() { fKey.setElided(true); }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, std::string key, std::string value,
                 std::string btn_label, request action, bool striped, float x,
                 float y, float width, float height) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = striped ? p.viewport_card_bg : 0u,
                 .visible = true});
    fKey.setText(std::move(key));
    fKey.setColour(p.text);
    fKey.apply({.anchor = scene::anchor::kCentreLeft,
                .origin = scene::anchor::kCentreLeft,
                .x = 12.0f,
                .y = 0.0f,
                .maxWidth = std::max(120.0f, width * 0.55f),
                .visible = true});
    fValue.setText(std::move(value));
    fValue.setColour(p.accent);
    fValue.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = width * 0.60f,
                  .y = 0.0f,
                  .maxWidth = std::max(60.0f, width * 0.24f),
                  .visible = true});
    fBtn.configure(sink, std::move(action), std::move(btn_label), 11.5f,
                   width - 78.0f, (height - 24.0f) * 0.5f, 68.0f, 24.0f,
                   m.button_radius, p.button_hover_bg, p.button_checked_bg,
                   p.text, std::nullopt, true);
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fKey);
    f(fValue);
    f(fBtn);
  }
};

struct shortcut_tile : scene::Node {
  nodes::Box<> fIconTile{0u};
  nodes::Icon fIcon{icons::globe(), 0u};
  nodes::Text fLabel{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  shortcut_tile() { fLabel.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, nodes::IconShape icon,
                 colour icon_colour, std::string label, request action, float x,
                 float y, float width, float height) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.popup_radius,
                 .background = 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    const float tile_sz = 48.0f;
    fIconTile.setColour(p.viewport_card_bg);
    fIconTile.apply({.anchor = scene::anchor::kTopCentre,
                     .origin = scene::anchor::kTopCentre,
                     .x = 0.0f,
                     .y = 10.0f,
                     .width = tile_sz,
                     .height = tile_sz,
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = 10.0f,
                     .border = scene::Border{.colour = p.viewport_card_border,
                                             .width = 1.0f},
                     .visible = true});
    fIcon.setShape(std::move(icon));
    fIcon.setColour(icon_colour);
    fIcon.apply({.anchor = scene::anchor::kTopCentre,
                 .origin = scene::anchor::kCentre,
                 .x = 0.0f,
                 .y = 34.0f,
                 .width = 20.0f,
                 .height = 20.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fLabel.setText(std::move(label));
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kBottomCentre,
                  .origin = scene::anchor::kBottomCentre,
                  .x = 0.0f,
                  .y = -10.0f,
                  .maxWidth = width - 12.0f,
                  .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIconTile);
    f(fIcon);
    f(fLabel);
  }
};

[[nodiscard]] inline std::string format_bytes(std::int64_t bytes) {
  if (bytes <= 0)
    return "0 B";
  if (bytes < 1024)
    return std::to_string(bytes) + " B";
  const auto fmt_tenths = [](std::int64_t val, std::int64_t unit,
                             const char *suffix) {
    const std::int64_t tenths = (val * 10 + unit / 2) / unit;
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) +
           suffix;
  };
  if (bytes < 1024LL * 1024)
    return fmt_tenths(bytes, 1024LL, " KB");
  if (bytes < 1024LL * 1024 * 1024)
    return fmt_tenths(bytes, 1024LL * 1024, " MB");
  return fmt_tenths(bytes, 1024LL * 1024 * 1024, " GB");
}

struct download_row : scene::Node {
  nodes::Icon fIcon{icons::downloads(), 0u};
  nodes::Text fName{"", 12.5f, 0u, true};
  nodes::Text fMeta{"", 11.0f, 0u, false};
  nodes::Box<> fTrack{0u};
  nodes::Box<> fFill{0u};

  download_row() {
    fName.setElided(true);
    fMeta.setElided(true);
  }

  void configure(const chrome_palette &p, const chrome_metrics &m,
                 const download_entry &item, float x, float y, float width,
                 float height) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = p.viewport_card_bg,
                 .visible = true});
    fIcon.setColour(item.complete ? p.accent : p.icon_dim);
    fIcon.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentre,
                 .x = 20.0f,
                 .y = 0.0f,
                 .width = 16.0f,
                 .height = 16.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fName.setText(item.filename.empty() ? "download" : item.filename);
    fName.setColour(p.text);
    fName.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 38.0f,
                 .y = 7.0f,
                 .maxWidth = std::max(60.0f, width - 50.0f),
                 .visible = true});
    std::string meta;
    if (item.canceled) {
      meta = "Canceled";
    } else if (item.complete) {
      meta = "Completed  -  " +
             format_bytes(item.total_bytes > 0 ? item.total_bytes
                                               : item.received_bytes);
    } else {
      const int pct = std::clamp(item.percent, 0, 100);
      meta = std::to_string(pct) + "%  -  " + format_bytes(item.received_bytes);
      if (item.total_bytes > 0)
        meta += " / " + format_bytes(item.total_bytes);
    }
    fMeta.setText(std::move(meta));
    fMeta.setColour(p.text_muted);
    fMeta.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 38.0f,
                 .y = 25.0f,
                 .maxWidth = std::max(60.0f, width - 50.0f),
                 .visible = true});

    const bool show_bar = item.in_progress && !item.complete && !item.canceled;
    const float bar_w = std::max(40.0f, width - 50.0f);
    const float pct_f = static_cast<float>(std::clamp(item.percent, 0, 100)) / 100.0f;
    fTrack.setColour(p.popup_separator);
    fTrack.apply({.anchor = scene::anchor::kBottomLeft,
                  .origin = scene::anchor::kBottomLeft,
                  .x = 38.0f,
                  .y = -6.0f,
                  .width = bar_w,
                  .height = 3.0f,
                  .relativeSize = scene::axes::kNone,
                  .cornerRadius = 1.5f,
                  .visible = show_bar});
    fFill.setColour(p.accent);
    fFill.apply({.anchor = scene::anchor::kBottomLeft,
                 .origin = scene::anchor::kBottomLeft,
                 .x = 38.0f,
                 .y = -6.0f,
                 .width = std::max(6.0f, bar_w * pct_f),
                 .height = 3.0f,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 1.5f,
                 .visible = show_bar});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIcon);
    f(fName);
    f(fMeta);
    f(fTrack);
    f(fFill);
  }
};

// Native skiff internal pages: about:newtab (Firefox Home), about:preferences
// (Firefox Settings), and about:config (advanced preference editor).
struct about_page_node : scene::Node {
  nodes::Box<> fBg{0u};
  nodes::Box<> fNavRail{0u};
  nodes::Box<> fNavSep{0u};
  nodes::Text fNavTitle{"Settings", 18.0f, 0u, true};
  text_pill_button fNavGeneral{};
  text_pill_button fNavPrivacy{};
  text_pill_button fNavConfig{};

  nodes::Text fHeading{"", 22.0f, 0u, true};
  nodes::Text fSubheading{"", 12.5f, 0u, false};

  // about:newtab (Firefox Home) controls.
  nodes::Text fNewtabTitle{"Progressive Browser", 30.0f, 0u, true};
  nodes::Text fNewtabSub{"", 13.0f, 0u, false};
  nodes::Box<> fNewtabSearchBox{0u};
  nodes::Icon fNewtabSearchIcon{icons::search_glass(), 0u};
  std::shared_ptr<text_sink> fNewtabSink = std::make_shared<text_sink>();
  widgets::TextArea<url_submit> fNewtabSearchInput{
      widgets::Theme{}, "Search with DuckDuckGo or enter address",
      url_submit{fNewtabSink}};
  nodes::Text fNewtabShortcutsLabel{"Shortcuts", 13.5f, 0u, true};
  std::array<shortcut_tile, 8> fShortcuts{};
  text_pill_button fNewtabMetaBtn{};

  // General section controls.
  nodes::Text fEraLabel{"Firefox UI Era", 14.0f, 0u, true};
  text_pill_button fEraProton{};
  text_pill_button fEraNova{};
  text_pill_button fEraPhoton{};
  text_pill_button fEraAustralis{};

  nodes::Text fThemeLabel{"Theme & Toolbar Density", 14.0f, 0u, true};
  text_pill_button fThemeDark{};
  text_pill_button fThemeLight{};
  text_pill_button fDensityCompact{};
  text_pill_button fDensityNormal{};
  text_pill_button fDensityTouch{};

  pref_toggle_row fOptVerticalTabs{};
  pref_toggle_row fOptBookmarksBar{};

  // Privacy & Profile section controls.
  nodes::Box<> fProfileSummaryCard{0u};
  nodes::Text fProfilePathText{"", 12.5f, 0u, true};
  nodes::Text fProfileStatsText{"", 12.0f, 0u, false};
  nodes::Text fProfileEngineText{"", 12.0f, 0u, false};
  text_pill_button fSaveNowBtn{};
  text_pill_button fClearHistBtn{};

  pref_toggle_row fOptRestoreSession{};
  pref_toggle_row fOptSaveHistory{};
  pref_toggle_row fOptEphemeralCache{};
  pref_toggle_row fOptBlockPings{};
  pref_toggle_row fOptBlock3pCookies{};

  // about:config table rows.
  std::array<config_pref_row, 10> fConfigRows{};

  about_page_node() {
    fNewtabSearchInput.setSingleLine(true);
    fProfilePathText.setElided(true);
    fProfileStatsText.setElided(true);
    fProfileEngineText.setElided(true);
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m,
                 std::string_view url, float x, float y, float width,
                 float height) {
    fNewtabSink->asked = sink;
    const bool active = is_internal_page(url);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .visible = active});
    if (!active)
      return;

    const bool is_newtab = (url == "about:newtab");
    const bool is_config = (url == "about:config");
    const bool is_privacy =
        !is_newtab && !is_config && state.prefs_section == "privacy";
    const bool is_general = !is_newtab && !is_config && !is_privacy;

    fBg.setColour(p.viewport_bg);
    fBg.apply({.anchor = scene::anchor::kTopLeft,
               .x = 0.0f,
               .y = 0.0f,
               .width = width,
               .height = height,
               .relativeSize = scene::axes::kNone,
               .visible = true});

    if (is_newtab) {
      // Hide settings navigation & preference panels.
      fNavRail.apply({.visible = false});
      fNavSep.apply({.visible = false});
      fNavTitle.apply({.visible = false});
      fNavGeneral.apply({.visible = false});
      fNavPrivacy.apply({.visible = false});
      fNavConfig.apply({.visible = false});
      fHeading.apply({.visible = false});
      fSubheading.apply({.visible = false});
      fEraLabel.apply({.visible = false});
      fEraProton.apply({.visible = false});
      fEraNova.apply({.visible = false});
      fEraPhoton.apply({.visible = false});
      fEraAustralis.apply({.visible = false});
      fThemeLabel.apply({.visible = false});
      fThemeDark.apply({.visible = false});
      fThemeLight.apply({.visible = false});
      fDensityCompact.apply({.visible = false});
      fDensityNormal.apply({.visible = false});
      fDensityTouch.apply({.visible = false});
      fOptVerticalTabs.hide();
      fOptBookmarksBar.hide();
      fProfileSummaryCard.apply({.visible = false});
      fProfilePathText.apply({.visible = false});
      fProfileStatsText.apply({.visible = false});
      fProfileEngineText.apply({.visible = false});
      fSaveNowBtn.apply({.visible = false});
      fClearHistBtn.apply({.visible = false});
      fOptRestoreSession.hide();
      fOptSaveHistory.hide();
      fOptEphemeralCache.hide();
      fOptBlockPings.hide();
      fOptBlock3pCookies.hide();
      for (auto &row : fConfigRows)
        row.hide();

      // Firefox Home centered layout.
      const float col_w = std::min(720.0f, std::max(320.0f, width - 64.0f));
      const float col_x = (width - col_w) * 0.5f;
      const float top_y = std::max(44.0f, height * 0.12f);

      fNewtabTitle.setColour(p.text);
      fNewtabTitle.apply({.anchor = scene::anchor::kTopCentre,
                          .origin = scene::anchor::kTopCentre,
                          .x = 0.0f,
                          .y = top_y,
                          .visible = true});
      fNewtabSub.setText(
          std::string("Firefox ") + std::string(era_name(state.era)) +
          "  -  Privacy-first Chromium engine");
      fNewtabSub.setColour(p.text_muted);
      fNewtabSub.apply({.anchor = scene::anchor::kTopCentre,
                        .origin = scene::anchor::kTopCentre,
                        .x = 0.0f,
                        .y = top_y + 42.0f,
                        .visible = true});

      const float sb_w = std::min(600.0f, col_w);
      const float sb_h = 46.0f;
      const float sb_x = (width - sb_w) * 0.5f;
      const float sb_y = top_y + 82.0f;
      const float sb_cy = sb_y + sb_h * 0.5f;
      fNewtabSearchBox.setColour(p.urlbar_bg);
      fNewtabSearchBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = sb_x,
           .y = sb_y,
           .width = sb_w,
           .height = sb_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = std::max(m.urlbar_radius, 8.0f),
           .border = scene::Border{.colour = p.urlbar_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x26000000u, .offsetY = 3.0f},
           .visible = true});
      fNewtabSearchIcon.setColour(p.icon_dim);
      fNewtabSearchIcon.apply({.anchor = scene::anchor::kTopLeft,
                               .origin = scene::anchor::kCentre,
                               .x = sb_x + 22.0f,
                               .y = sb_cy,
                               .width = 16.0f,
                               .height = 16.0f,
                               .relativeSize = scene::axes::kNone,
                               .visible = true});
      widgets::Theme nt_theme{};
      nt_theme.fSurface = p.urlbar_bg;
      nt_theme.fText = p.text;
      nt_theme.fTextDim = p.text_dim;
      nt_theme.fTextFaint = p.text_muted;
      nt_theme.fAccent = p.accent;
      nt_theme.fCorner = 0.0f;
      nt_theme.fFontSize = 14.5f;
      nt_theme.fPaddingX = 6.0f;
      fNewtabSearchInput.setTheme(nt_theme);
      fNewtabSearchInput.setFontSize(14.5f);
      fNewtabSearchInput.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = sb_x + 38.0f,
           .y = textarea_top_for_center(sb_cy, 14.5f),
           .width = sb_w - 50.0f,
           .relativeSize = scene::axes::kNone,
           .background = 0u,
           .visible = true});

      const float grid_top = sb_y + sb_h + 40.0f;
      fNewtabShortcutsLabel.setColour(p.text_dim);
      fNewtabShortcutsLabel.apply({.anchor = scene::anchor::kTopLeft,
                                   .x = col_x,
                                   .y = grid_top,
                                   .visible = true});

      struct tile_def {
        nodes::IconShape icon;
        colour col;
        std::string label;
        request act;
      };
      std::vector<tile_def> tiles;
      tiles.reserve(8);
      for (const auto &bm : state.bookmarks) {
        if (tiles.size() >= 6)
          break;
        tiles.push_back({icons::globe(), p.accent, bm.title, navigate{bm.url}});
      }
      tiles.push_back(
          {icons::settings(), p.icon, "Settings", open_settings{}});
      if (tiles.size() < 8) {
        tiles.push_back({icons::shield(), p.accent, "about:config",
                         open_about_config{}});
      }

      const int cols = col_w >= 540.0f ? 4 : 2;
      const float tile_gap = 14.0f;
      const float tile_w =
          (col_w - tile_gap * static_cast<float>(cols - 1)) /
          static_cast<float>(cols);
      const float tile_h = 92.0f;
      for (std::size_t i = 0; i < fShortcuts.size(); ++i) {
        if (i < tiles.size()) {
          const int c = static_cast<int>(i) % cols;
          const int r = static_cast<int>(i) / cols;
          const float tx = col_x + static_cast<float>(c) * (tile_w + tile_gap);
          const float ty =
              grid_top + 28.0f + static_cast<float>(r) * (tile_h + 12.0f);
          fShortcuts[i].configure(sink, p, m, std::move(tiles[i].icon),
                                  tiles[i].col, std::move(tiles[i].label),
                                  std::move(tiles[i].act), tx, ty, tile_w,
                                  tile_h);
        } else {
          fShortcuts[i].hide();
        }
      }

      const std::string meta_txt =
          std::string("Profile: ") +
          (state.ephemeral_mode ? "Ephemeral RAM-only" : "Persistent") +
          "   |   Customize Firefox Era & Privacy...";
      const float meta_w =
          std::min(col_w, measure_ui_text(meta_txt, 12.0f) + 32.0f);
      fNewtabMetaBtn.configure(
          sink, open_settings{}, meta_txt, 12.0f, (width - meta_w) * 0.5f,
          std::max(grid_top + 240.0f, height - 56.0f), meta_w, 32.0f,
          m.button_radius, p.viewport_card_bg, p.button_hover_bg, p.text_dim,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      return;
    }

    // Hide New Tab controls on about:preferences / about:config.
    fNewtabTitle.apply({.visible = false});
    fNewtabSub.apply({.visible = false});
    fNewtabSearchBox.apply({.visible = false});
    fNewtabSearchIcon.apply({.visible = false});
    fNewtabSearchInput.apply({.visible = false});
    fNewtabShortcutsLabel.apply({.visible = false});
    for (auto &sc : fShortcuts)
      sc.hide();
    fNewtabMetaBtn.apply({.visible = false});

    const float nav_w = std::min(220.0f, width * 0.25f);
    fNavRail.setColour(p.toolbar_bg);
    fNavRail.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = 0.0f,
                    .width = nav_w,
                    .height = height,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});
    fNavSep.setColour(p.chrome_separator);
    fNavSep.apply({.anchor = scene::anchor::kTopLeft,
                   .x = nav_w - 1.0f,
                   .y = 0.0f,
                   .width = 1.0f,
                   .height = height,
                   .relativeSize = scene::axes::kNone,
                   .visible = true});

    fNavTitle.setColour(p.text);
    fNavTitle.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 20.0f,
                     .y = 22.0f,
                     .visible = true});

    const auto nav_btn = [&](text_pill_button &btn, std::string label,
                             bool selected, request act, float by) {
      btn.configure(sink, std::move(act), std::move(label), 13.0f, 12.0f, by,
                    nav_w - 24.0f, 34.0f, m.button_radius,
                    selected ? p.button_checked_bg : 0u, p.button_hover_bg,
                    selected ? p.accent : p.text, std::nullopt, true);
    };
    nav_btn(fNavGeneral, "General & Appearance", is_general,
            is_config ? request{open_settings{}}
                      : request{set_prefs_section{"general"}},
            64.0f);
    nav_btn(fNavPrivacy, "Privacy & Profile", is_privacy,
            set_prefs_section{"privacy"}, 104.0f);
    nav_btn(fNavConfig, "about:config", is_config, open_about_config{}, 144.0f);

    const float body_x = nav_w + 36.0f;
    const float body_w = std::min(760.0f, std::max(260.0f, width - body_x - 36.0f));

    if (is_config) {
      fHeading.setText("Advanced Preferences (about:config)");
      fSubheading.setText(
          "Typed Progressive Browser preferences persisted atomically to prefs.json.");
    } else if (is_privacy) {
      fHeading.setText("Privacy & Profile Storage");
      fSubheading.setText(
          "Control session restoration, bookmarks, browsing history, and Chromium engine cache persistence.");
    } else {
      fHeading.setText("General & Firefox Era");
      fSubheading.setText(
          "Switch multi-era Firefox chrome skins, density, and tab layout without restarting the engine.");
    }
    fHeading.setColour(p.text);
    fHeading.apply({.anchor = scene::anchor::kTopLeft,
                    .x = body_x,
                    .y = 24.0f,
                    .visible = true});
    fSubheading.setColour(p.text_muted);
    fSubheading.apply({.anchor = scene::anchor::kTopLeft,
                       .x = body_x,
                       .y = 56.0f,
                       .maxWidth = body_w,
                       .visible = true});

    // ---- General section ----
    if (is_general) {
      fEraLabel.setColour(p.text);
      fEraLabel.apply({.anchor = scene::anchor::kTopLeft,
                       .x = body_x,
                       .y = 96.0f,
                       .visible = true});
      const float era_w = (body_w - 24.0f) * 0.25f;
      const auto place_era = [&](text_pill_button &btn, std::string lbl,
                                 ui_era e, int idx) {
        const bool sel = state.era == e;
        btn.configure(
            sink, set_era{e}, std::move(lbl), 12.5f,
            body_x + static_cast<float>(idx) * (era_w + 8.0f), 124.0f, era_w,
            36.0f, m.button_radius,
            sel ? p.button_checked_bg : p.viewport_card_bg, p.button_hover_bg,
            sel ? p.accent : p.text,
            scene::Border{.colour = sel ? p.accent : p.viewport_card_border,
                          .width = sel ? 1.5f : 1.0f},
            true);
      };
      place_era(fEraProton, "Proton (136+)", ui_era::proton, 0);
      place_era(fEraNova, "Nova (2026)", ui_era::nova, 1);
      place_era(fEraPhoton, "Photon (57-88)", ui_era::photon, 2);
      place_era(fEraAustralis, "Australis (29-56)", ui_era::australis, 3);

      fThemeLabel.setColour(p.text);
      fThemeLabel.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = 182.0f,
                         .visible = true});
      const auto place_opt = [&](text_pill_button &btn, std::string lbl,
                                 bool sel, request act, float bx, float bw) {
        btn.configure(
            sink, std::move(act), std::move(lbl), 12.5f, bx, 210.0f, bw, 34.0f,
            m.button_radius, sel ? p.button_checked_bg : p.viewport_card_bg,
            p.button_hover_bg, sel ? p.accent : p.text,
            scene::Border{.colour = sel ? p.accent : p.viewport_card_border,
                          .width = 1.0f},
            true);
      };
      place_opt(fThemeDark, "Dark", state.scheme == color_scheme::dark,
                toggle_scheme{}, body_x, 96.0f);
      place_opt(fThemeLight, "Light", state.scheme == color_scheme::light,
                toggle_scheme{}, body_x + 104.0f, 96.0f);
      place_opt(fDensityCompact, "Compact",
                state.density == ui_density::compact,
                set_density{ui_density::compact}, body_x + 224.0f, 96.0f);
      place_opt(fDensityNormal, "Normal", state.density == ui_density::normal,
                set_density{ui_density::normal}, body_x + 328.0f, 96.0f);
      place_opt(fDensityTouch, "Touch", state.density == ui_density::touch,
                set_density{ui_density::touch}, body_x + 432.0f, 96.0f);

      fOptVerticalTabs.configure(
          sink, p, m, "Vertical Tabs (Firefox 136+ Revamped Sidebar)",
          "Move tabs into the collapsible left sidebar with pinned tiles and tools rail.",
          state.vertical_tabs, toggle_vertical_tabs{}, body_x, 268.0f, body_w,
          54.0f);
      fOptBookmarksBar.configure(
          sink, p, m, "Show Bookmarks Toolbar (Ctrl+Shift+B)",
          "Display PersonalToolbar below the navigation bar.",
          state.show_bookmarks_bar, toggle_bookmarks_bar{}, body_x, 332.0f,
          body_w, 54.0f);
    } else {
      fEraLabel.apply({.visible = false});
      fEraProton.apply({.visible = false});
      fEraNova.apply({.visible = false});
      fEraPhoton.apply({.visible = false});
      fEraAustralis.apply({.visible = false});
      fThemeLabel.apply({.visible = false});
      fThemeDark.apply({.visible = false});
      fThemeLight.apply({.visible = false});
      fDensityCompact.apply({.visible = false});
      fDensityNormal.apply({.visible = false});
      fDensityTouch.apply({.visible = false});
      fOptVerticalTabs.hide();
      fOptBookmarksBar.hide();
    }

    // ---- Privacy & Profile section ----
    if (is_privacy) {
      fProfileSummaryCard.setColour(p.viewport_card_bg);
      fProfileSummaryCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = 92.0f,
           .width = body_w,
           .height = 104.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fProfilePathText.setText(
          state.ephemeral_mode
              ? "Profile directory: Ephemeral RAM-only session (--ephemeral)"
              : ("Profile directory: " + state.profile_dir));
      fProfilePathText.setColour(p.text);
      fProfilePathText.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x + 16.0f,
                              .y = 106.0f,
                              .maxWidth = body_w - 32.0f,
                              .visible = true});
      fProfileStatsText.setText(
          "Status: " + state.last_saved_status + "   |   Tabs: " +
          std::to_string(state.tabs.size()) + "   |   Bookmarks: " +
          std::to_string(state.bookmarks.size()) + "   |   History: " +
          std::to_string(state.history_log.size()));
      fProfileStatsText.setColour(p.accent);
      fProfileStatsText.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 16.0f,
                               .y = 132.0f,
                               .maxWidth = body_w - 250.0f,
                               .visible = true});
      fProfileEngineText.setText(
          state.engine_persistent
              ? "Chromium engine storage: Persistent (<profile>/engine, cookies & cache kept)"
              : "Chromium engine storage: RAM-only ephemeral cache (cleared on exit)");
      fProfileEngineText.setColour(p.text_muted);
      fProfileEngineText.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 16.0f,
                                .y = 158.0f,
                                .maxWidth = body_w - 250.0f,
                                .visible = true});
      fSaveNowBtn.configure(
          sink, save_profile_now{}, "Save Profile Now", 12.0f,
          body_x + body_w - 248.0f, 148.0f, 126.0f, 32.0f, m.button_radius,
          p.button_checked_bg, p.button_hover_bg, p.text, std::nullopt,
          !state.ephemeral_mode);
      fClearHistBtn.configure(sink, clear_history{}, "Clear History", 12.0f,
                              body_x + body_w - 114.0f, 148.0f, 100.0f, 32.0f,
                              m.button_radius, p.button_hover_bg,
                              p.close_hover_bg, p.text, std::nullopt, true);

      float py = 212.0f;
      fOptRestoreSession.configure(
          sink, p, m, "Restore previous session on startup",
          "Reopen tabs, pinned state, container identities, and recently closed tabs from session.json.",
          state.prefs.restore_session, toggle_pref_restore_session{}, body_x,
          py, body_w, 52.0f);
      py += 60.0f;
      fOptSaveHistory.configure(
          sink, p, m, "Remember browsing history",
          "Persist visited URLs and titles in history.json for Sidebar History and Megabar suggestions.",
          state.prefs.save_history, toggle_pref_save_history{}, body_x, py,
          body_w, 52.0f);
      py += 60.0f;
      fOptEphemeralCache.configure(
          sink, p, m, "RAM-only Chromium engine cache (takes effect on restart)",
          "Keep bookmarks and prefs on disk while running Chromium cookies and HTTP cache purely in memory.",
          state.prefs.ephemeral_engine_cache, toggle_pref_ephemeral_cache{},
          body_x, py, body_w, 52.0f);
      py += 60.0f;
      fOptBlockPings.configure(
          sink, p, m, "Disable HTML <a ping> hyperlink auditing",
          "Suppress background link-click tracking pings (Stage 1b engine patch + --no-pings).",
          state.prefs.block_hyperlink_auditing, toggle_pref_block_pings{},
          body_x, py, body_w, 52.0f);
      py += 60.0f;
      fOptBlock3pCookies.configure(
          sink, p, m, "Block third-party cookies by default",
          "Enforce strict cross-site cookie isolation across containers and sessions.",
          state.prefs.block_third_party_cookies, toggle_pref_block_3p_cookies{},
          body_x, py, body_w, 52.0f);
    } else {
      fProfileSummaryCard.apply({.visible = false});
      fProfilePathText.apply({.visible = false});
      fProfileStatsText.apply({.visible = false});
      fProfileEngineText.apply({.visible = false});
      fSaveNowBtn.apply({.visible = false});
      fClearHistBtn.apply({.visible = false});
      fOptRestoreSession.hide();
      fOptSaveHistory.hide();
      fOptEphemeralCache.hide();
      fOptBlockPings.hide();
      fOptBlock3pCookies.hide();
    }

    // ---- about:config table ----
    if (is_config) {
      const auto next_era = [](ui_era e) {
        switch (e) {
        case ui_era::proton: return ui_era::nova;
        case ui_era::nova: return ui_era::photon;
        case ui_era::photon: return ui_era::australis;
        case ui_era::australis: return ui_era::proton;
        }
        return ui_era::proton;
      };
      const auto next_density = [](ui_density d) {
        switch (d) {
        case ui_density::compact: return ui_density::normal;
        case ui_density::normal: return ui_density::touch;
        case ui_density::touch: return ui_density::compact;
        }
        return ui_density::normal;
      };
      struct row_def {
        std::string key;
        std::string val;
        std::string btn;
        request act;
      };
      const std::array<row_def, 10> defs{{
          {"pb.ui.era", std::string(era_key(state.era)), "Cycle",
           set_era{next_era(state.era)}},
          {"pb.ui.color_scheme", std::string(scheme_key(state.scheme)), "Toggle",
           toggle_scheme{}},
          {"pb.ui.density", std::string(density_key(state.density)), "Cycle",
           set_density{next_density(state.density)}},
          {"pb.ui.vertical_tabs", state.vertical_tabs ? "true" : "false",
           "Toggle", toggle_vertical_tabs{}},
          {"pb.ui.bookmarks_bar", state.show_bookmarks_bar ? "true" : "false",
           "Toggle", toggle_bookmarks_bar{}},
          {"pb.session.restore",
           state.prefs.restore_session ? "true" : "false", "Toggle",
           toggle_pref_restore_session{}},
          {"pb.history.save", state.prefs.save_history ? "true" : "false",
           "Toggle", toggle_pref_save_history{}},
          {"pb.engine.ephemeral_cache",
           state.prefs.ephemeral_engine_cache ? "true" : "false", "Toggle",
           toggle_pref_ephemeral_cache{}},
          {"pb.privacy.block_hyperlink_auditing",
           state.prefs.block_hyperlink_auditing ? "true" : "false", "Toggle",
           toggle_pref_block_pings{}},
          {"pb.privacy.block_third_party_cookies",
           state.prefs.block_third_party_cookies ? "true" : "false", "Toggle",
           toggle_pref_block_3p_cookies{}},
      }};
      for (std::size_t i = 0; i < fConfigRows.size(); ++i) {
        fConfigRows[i].configure(sink, p, m, defs[i].key, defs[i].val,
                                 defs[i].btn, defs[i].act, (i % 2) == 0, body_x,
                                 96.0f + static_cast<float>(i) * 38.0f, body_w,
                                 36.0f);
      }
    } else {
      for (auto &row : fConfigRows)
        row.hide();
    }
  }

  void forEachChild(auto &&f) {
    f(fBg);
    f(fNewtabTitle);
    f(fNewtabSub);
    f(fNewtabSearchBox);
    f(fNewtabSearchIcon);
    f(fNewtabSearchInput);
    f(fNewtabShortcutsLabel);
    for (auto &sc : fShortcuts)
      f(sc);
    f(fNewtabMetaBtn);
    f(fNavRail);
    f(fNavSep);
    f(fNavTitle);
    f(fNavGeneral);
    f(fNavPrivacy);
    f(fNavConfig);
    f(fHeading);
    f(fSubheading);
    f(fEraLabel);
    f(fEraProton);
    f(fEraNova);
    f(fEraPhoton);
    f(fEraAustralis);
    f(fThemeLabel);
    f(fThemeDark);
    f(fThemeLight);
    f(fDensityCompact);
    f(fDensityNormal);
    f(fDensityTouch);
    f(fOptVerticalTabs);
    f(fOptBookmarksBar);
    f(fProfileSummaryCard);
    f(fProfilePathText);
    f(fProfileStatsText);
    f(fProfileEngineText);
    f(fSaveNowBtn);
    f(fClearHistBtn);
    f(fOptRestoreSession);
    f(fOptSaveHistory);
    f(fOptEphemeralCache);
    f(fOptBlockPings);
    f(fOptBlock3pCookies);
    for (auto &row : fConfigRows)
      f(row);
  }
};

struct browser_window : scene::Node {
  // Chrome backgrounds.
  nodes::Box<> fFrameBg{0u};
  nodes::Box<> fTabStripSep{0u};
  nodes::Box<> fNavBg{0u};
  nodes::Box<> fBookmarksBg{0u};
  nodes::Box<> fChromeSep{0u};

  // Horizontal TabsToolbar controls.
  chrome_button fTabScrollLeftBtn{icons::arrow_left()};
  chrome_button fTabScrollRightBtn{icons::arrow_right()};
  std::vector<std::unique_ptr<tab_node>> fTabs;
  chrome_button fNewTabBtn{icons::plus()};
  chrome_button fWinMinBtn{icons::win_minimize()};
  chrome_button fWinMaxBtn{icons::win_maximize()};
  chrome_button fWinCloseBtn{icons::win_close()};

  // NavBar controls.
  chrome_button fBackBtn{icons::back()};
  chrome_button fForwardBtn{icons::forward()};
  chrome_button fReloadBtn{icons::reload()};

  // Unified Firefox Urlbar (with domain highlight display + focused TextArea).
  nodes::Box<> fUrlbarBox{0u};
  chrome_button fShieldBtn{icons::shield()};
  chrome_button fLockBtn{icons::lock()};
  nodes::Box<> fIdentitySep{0u};
  url_display fUrlDisplay{};
  std::shared_ptr<text_sink> fUrlSink = std::make_shared<text_sink>();
  widgets::TextArea<url_submit> fUrlInput{
      widgets::Theme{}, "Search or enter address", url_submit{fUrlSink}};
  text_pill_button fContainerBadge{};
  chrome_button fPageActionsBtn{icons::more()};
  chrome_button fStarBtn{icons::star(false)};

  // Australis separate Search Bar.
  nodes::Box<> fSearchBox{0u};
  nodes::Icon fSearchGlassIcon{icons::search_glass(), 0u};
  std::shared_ptr<text_sink> fSearchSink = std::make_shared<text_sink>();
  widgets::TextArea<search_submit_cb> fSearchInput{
      widgets::Theme{}, "Search", search_submit_cb{fSearchSink}};

  // Right / Left NavBar utility controls.
  chrome_button fDownloadsBtn{icons::downloads()};
  chrome_button fSidebarBtn{icons::sidebar(false)};
  chrome_button fMenuBtn{icons::app_menu()};

  // Bookmarks bar items.
  std::vector<std::unique_ptr<bookmark_node>> fBookmarkNodes;

  // Firefox 136+ Revamped Sidebar (Vertical Tabs + Tools rail + Panels).
  nodes::Box<> fVertBg{0u};
  nodes::Box<> fVertSep{0u};
  nodes::Box<> fVertPinSep{0u};
  std::vector<std::unique_ptr<vertical_tab_node>> fVertTabs;
  text_pill_button fVertNewTabBtn{};
  chrome_button fVertNewTabIconBtn{icons::plus()};
  nodes::Box<> fVertToolsSep{0u};
  chrome_button fSideBookmarksBtn{icons::bookmarks_icon()};
  chrome_button fSideHistoryBtn{icons::history()};
  chrome_button fSideTabsToggleBtn{icons::tabs_icon()};
  chrome_button fSideSettingsBtn{icons::settings()};

  // Secondary Sidebar Panel (Bookmarks / History).
  nodes::Box<> fPanelBg{0u};
  nodes::Box<> fPanelSep{0u};
  nodes::Text fPanelHeading{"", 14.0f, 0u, true};
  chrome_button fPanelCloseBtn{icons::close_small()};
  nodes::Box<> fPanelHeaderSep{0u};
  std::array<sidebar_list_row, 12> fPanelRows{};

  // BrowserViewport: live Chromium/CEF OSR surface + native about: pages + fallback.
  nodes::Box<> fViewportBg{0u};
  browser_viewport fViewport{};
  about_page_node fAboutPage{};
  nodes::Box<> fCardBg{0u};
  nodes::Text fCardBrand{"Progressive Browser", 24.0f, 0u, true};
  nodes::Text fCardTitle{"", 15.0f, 0u, false};
  nodes::Text fCardUrl{"", 13.0f, 0u, false};
  nodes::Text fCardMeta{"", 12.5f, 0u, false};
  nodes::Text fCardEngine{"", 12.0f, 0u, false};

  // Firefox FindBar (Ctrl+F).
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

  // Firefox StatusPanel.
  nodes::Box<> fStatusBox{0u};
  nodes::Text fStatusText{"", 11.5f, 0u, false};

  // Firefox Tab Hover Preview card.
  nodes::Box<> fPreviewCard{0u};
  favicon_view fPreviewFavicon{};
  nodes::Text fPreviewTitle{"", 12.5f, 0u, true};
  nodes::Icon fPreviewLock{icons::lock(), 0u};
  nodes::Text fPreviewHost{"", 11.5f, 0u, false};

  // Dismiss backdrop for open popups.
  click_catcher fDismissShade{};

  // Firefox Megabar Urlbar results dropdown popup.
  nodes::Box<> fMegabarCard{0u};
  nodes::Box<> fMegabarSep{0u};
  std::array<megabar_row, 6> fMegabarRows{};

  // Native Firefox Site Identity & Tracking Protection popup.
  nodes::Box<> fIdentityCard{0u};
  nodes::Text fIdentityHost{"", 14.0f, 0u, true};
  nodes::Text fIdentityStatus{"", 12.5f, 0u, false};
  nodes::Box<> fIdentityPopupSep1{0u};
  nodes::Text fIdentityProtTitle{"Enhanced Tracking Protection", 12.5f, 0u, true};
  nodes::Text fIdentityProtLine1{"", 12.0f, 0u, false};
  nodes::Text fIdentityProtLine2{"", 12.0f, 0u, false};
  nodes::Box<> fIdentityPopupSep2{0u};
  nodes::Text fIdentityProfileLine{"", 11.5f, 0u, false};
  menu_row fIdentitySettingsRow{};

  // Native Firefox Downloads popup panel (Ctrl+J / toolbar Downloads button).
  nodes::Box<> fDownloadsCard{0u};
  nodes::Text fDownloadsHeader{"Downloads", 14.0f, 0u, true};
  nodes::Text fDownloadsDirHint{"~/Downloads", 11.5f, 0u, false};
  nodes::Box<> fDownloadsSep{0u};
  nodes::Text fDownloadsEmptyTitle{"No downloads yet", 13.0f, 0u, true};
  nodes::Text fDownloadsEmptyHint{
      "Files downloaded from web pages are saved in ~/Downloads.", 11.5f, 0u,
      false};
  std::array<download_row, 6> fDownloadRows{};

  // Native Firefox Context Menu (for Tabs & Live Chromium Web Pages).
  nodes::Box<> fCtxCard{0u};
  std::array<menu_row, 11> fCtxRows{};
  nodes::Box<> fCtxSep1{0u};
  nodes::Box<> fCtxSep2{0u};

  // Native Firefox AppMenu overlay (with Vertical Tabs, Settings, Zoom, 4 Eras).
  nodes::Box<> fMenuCard{0u};
  menu_row fMenuNewTab{};
  menu_row fMenuFind{};
  menu_row fMenuBookmarks{};
  menu_row fMenuVerticalTabs{};
  menu_row fMenuSettings{};
  menu_row fMenuAboutConfig{};
  nodes::Box<> fMenuSep1{0u};
  nodes::Text fMenuZoomLabel{"Zoom", 13.0f, 0u, false};
  chrome_button fMenuZoomOut{icons::minus()};
  text_pill_button fMenuZoomReset{};
  chrome_button fMenuZoomIn{icons::plus()};
  nodes::Box<> fMenuSep2{0u};
  menu_row fMenuTheme{};
  menu_row fMenuEraProton{};
  menu_row fMenuEraNova{};
  menu_row fMenuEraPhoton{};
  menu_row fMenuEraAustralis{};

  requests *fSink = nullptr;
  tab_id fSyncedTab{};
  std::string fSyncedUrl;
  std::vector<tab_id> fKnownTabIds;
  std::size_t fActiveTabSlot = 0;
  std::optional<bool> fAppliedNovaIcons;
  std::optional<bool> fAppliedLoadingIcon;
  std::unordered_map<std::uint64_t, cached_favicon> fFavicons;
  std::vector<std::uint8_t> fFaviconScratch;

  browser_window() {
    this->apply({.fill = true});
    fUrlInput.setSingleLine(true);
    fSearchInput.setSingleLine(true);
    fFindInput.setSingleLine(true);
    fCardTitle.setElided(true);
    fCardUrl.setElided(true);
    fStatusText.setElided(true);
    fPreviewTitle.setElided(true);
    fPreviewHost.setElided(true);
    fIdentityHost.setElided(true);
    fIdentityProtLine1.setElided(true);
    fIdentityProtLine2.setElided(true);
    fIdentityProfileLine.setElided(true);
    fDownloadsEmptyHint.setElided(true);
  }

  [[nodiscard]] widgets::TextArea<url_submit> &url_input() noexcept {
    return fUrlInput;
  }

  [[nodiscard]] const skia::SkRect &viewport_bounds() const noexcept {
    return fViewport.fState.fBounds;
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
    const bool alt = press.modifiers.has<mod::alt>();
    if (press.key == keys::kEscape) {
      fSink->ask(close_popups{});
      fSink->ask(close_find{});
      reply.handle();
    } else if (alt && !ctrl && press.key == keys::kLeft) {
      fSink->ask(go_back{});
      reply.handle();
    } else if (alt && !ctrl && press.key == keys::kRight) {
      fSink->ask(go_forward{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kT) {
      fSink->ask(reopen_closed_tab{});
      reply.handle();
    } else if (ctrl && press.key == keys::kT) {
      fSink->ask(new_tab{});
      reply.handle();
    } else if (ctrl && press.key == keys::kL) {
      fSink->ask(open_urlbar{});
      reply.handle();
    } else if (ctrl && press.key == keys::kR) {
      fSink->ask(reload_tab{});
      reply.handle();
    } else if (ctrl && press.key == keys::kF) {
      fSink->ask(toggle_find{});
      reply.handle();
    } else if (ctrl && press.key == keys::kJ) {
      fSink->ask(toggle_downloads_popup{});
      reply.handle();
    } else if (ctrl && press.key == keys::k0) {
      fSink->ask(zoom_change{0});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kB) {
      fSink->ask(toggle_bookmarks_bar{});
      reply.handle();
    } else if (ctrl && press.key == keys::kW) {
      fSink->ask(close_tab{fSyncedTab});
      reply.handle();
    } else if (ctrl && press.key == keys::kTab) {
      fSink->ask(cycle_tab{shift ? -1 : +1});
      reply.handle();
    } else if (ctrl) {
      const std::array<scene::Key, 9> digits{
          keys::k1, keys::k2, keys::k3, keys::k4, keys::k5,
          keys::k6, keys::k7, keys::k8, keys::k9};
      for (std::size_t i = 0; i < digits.size(); ++i) {
        if (press.key == digits[i] && i < fKnownTabIds.size()) {
          fSink->ask(select_tab{fKnownTabIds[i]});
          reply.handle();
          break;
        }
      }
    }
  }

  skia::Sp<skia::SkImage> favicon_for(tab_id id) const {
    const auto it = fFavicons.find(id.value);
    return it == fFavicons.end() ? nullptr : it->second.image;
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

    fKnownTabIds.clear();
    fKnownTabIds.reserve(state.tabs.size());
    bool any_visual_update = false;
    for (const tab &one : state.tabs) {
      fKnownTabIds.push_back(one.id);
      if (eng && eng->is_live()) {
        cached_favicon &slot = fFavicons[one.id.value];
        int fw = 0, fh = 0;
        if (eng->copy_favicon_if_newer(one.id, slot.rev, fFaviconScratch, fw,
                                       fh)) {
          slot.image = skia::imageFromRGBA(fw, fh, fFaviconScratch.data());
          any_visual_update = true;
        }
      }
    }

    // Update era-specific vector icon sets (Proton vs Nova 2026) when switched.
    const bool loading_now = active && active->loading;
    if (!fAppliedNovaIcons || *fAppliedNovaIcons != m.nova_icons) {
      fAppliedNovaIcons = m.nova_icons;
      fBackBtn.set_shape(icons::back(m.nova_icons));
      fForwardBtn.set_shape(icons::forward(m.nova_icons));
      fMenuBtn.set_shape(icons::app_menu(m.nova_icons));
      fTabScrollLeftBtn.set_shape(icons::arrow_left(m.nova_icons));
      fTabScrollRightBtn.set_shape(icons::arrow_right(m.nova_icons));
      fAppliedLoadingIcon.reset();
    }
    if (!fAppliedLoadingIcon || *fAppliedLoadingIcon != loading_now) {
      fAppliedLoadingIcon = loading_now;
      fReloadBtn.set_shape(loading_now ? icons::close_small()
                                       : icons::reload(m.nova_icons));
    }

    // 1. Horizontal TabsToolbar (collapsed when Vertical Tabs mode is active).
    const bool show_horiz_tabs = !state.vertical_tabs;
    const float tab_strip_h = show_horiz_tabs ? m.tab_strip_height : 0.0f;

    fFrameBg.setColour(p.frame_bg);
    fFrameBg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = 0.0f,
                    .width = width,
                    .height = tab_strip_h,
                    .relativeSize = scene::axes::kNone,
                    .visible = show_horiz_tabs});

    const bool has_strip_sep =
        show_horiz_tabs && (p.tab_strip_bottom_border >> 24) != 0;
    fTabStripSep.setColour(p.tab_strip_bottom_border);
    fTabStripSep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 0.0f,
                        .y = tab_strip_h - 1.0f,
                        .width = width,
                        .height = 1.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = has_strip_sep});

    const float win_btn_w = 38.0f;
    const float win_controls_w = win_btn_w * 3.0f + 8.0f;
    const float win_x0 = std::max(0.0f, width - win_btn_w * 3.0f - 4.0f);

    if (show_horiz_tabs) {
      const float win_btn_h =
          m.floating_tabs ? 30.0f : (m.tab_strip_height - 2.0f);
      const float win_btn_y = (m.tab_strip_height - win_btn_h) * 0.5f;
      const float win_radius = m.floating_tabs ? m.button_radius : 0.0f;
      fWinMinBtn.configure(sink, window_minimize{}, win_x0, win_btn_y,
                           win_btn_w, win_btn_h, win_radius, 12.0f, 0u,
                           p.button_hover_bg, p.icon_dim, true, true);
      fWinMaxBtn.configure(sink, window_maximize{}, win_x0 + win_btn_w,
                           win_btn_y, win_btn_w, win_btn_h, win_radius, 12.0f,
                           0u, p.button_hover_bg, p.icon_dim, true, true);
      fWinCloseBtn.configure(sink, window_close{}, win_x0 + win_btn_w * 2.0f,
                             win_btn_y, win_btn_w, win_btn_h, win_radius, 12.0f,
                             0u, p.close_hover_bg, p.icon_dim, true, true);
    }

    // Horizontal tab layout with Pinned Tabs + Overflow scroll buttons.
    const std::size_t tab_count = state.tabs.size();
    while (fTabs.size() < tab_count)
      fTabs.push_back(std::make_unique<tab_node>());

    fActiveTabSlot = 0;
    std::optional<std::size_t> preview_slot;
    if (show_horiz_tabs) {
      const float tab_left_pad =
          m.floating_tabs ? 8.0f : (m.curved_tabs ? 6.0f : 0.0f);
      const float new_tab_btn_size = 28.0f;
      const float pinned_w = 36.0f;
      std::size_t pinned_count = 0;
      for (const tab &t : state.tabs)
        if (t.pinned)
          ++pinned_count;
      const std::size_t regular_count = tab_count - pinned_count;
      const float pinned_total_w =
          pinned_count > 0
              ? static_cast<float>(pinned_count) * (pinned_w + 4.0f) + 6.0f
              : 0.0f;
      float avail_regular_w =
          std::max(m.tab_min_width, width - tab_left_pad - pinned_total_w -
                                        win_controls_w - new_tab_btn_size - 24.0f);
      const float min_needed_w =
          regular_count > 0
              ? static_cast<float>(regular_count) * m.tab_min_width +
                    std::max(0.0f, m.tab_gap) *
                        static_cast<float>(regular_count > 1 ? regular_count - 1
                                                             : 0)
              : 0.0f;
      const bool overflow = regular_count > 1 && min_needed_w > avail_regular_w;
      const float scroll_btn_w = 24.0f;
      if (overflow)
        avail_regular_w =
            std::max(m.tab_min_width, avail_regular_w - scroll_btn_w * 2.0f - 8.0f);

      float tab_x = tab_left_pad;
      // Place pinned tabs first.
      for (std::size_t i = 0; i < tab_count; ++i) {
        const tab &one = state.tabs[i];
        if (!one.pinned)
          continue;
        const bool selected = (one.id == state.active_tab);
        if (selected)
          fActiveTabSlot = i;
        fTabs[i]->configure(sink, p, m, one, favicon_for(one.id), selected,
                            false, tab_x, m.tab_margin_y, pinned_w,
                            m.tab_height);
        if ((state.forced_preview_tab && *state.forced_preview_tab == one.id) ||
            (!selected && fTabs[i]->fState.hovered()))
          preview_slot = i;
        tab_x += pinned_w + 4.0f;
      }
      if (pinned_count > 0)
        tab_x += 6.0f;

      const std::size_t visible_regular =
          overflow
              ? std::max<std::size_t>(
                    1, static_cast<std::size_t>(
                           avail_regular_w /
                           (m.tab_min_width + std::max(0.0f, m.tab_gap))))
              : regular_count;
      const std::size_t max_scroll =
          regular_count > visible_regular ? regular_count - visible_regular : 0;
      const std::size_t scroll_off = std::min<std::size_t>(
          static_cast<std::size_t>(std::max(0, state.tab_scroll_offset)),
          max_scroll);

      if (overflow) {
        fTabScrollLeftBtn.configure(
            sink, scroll_tabs{-1}, tab_x,
            (m.tab_strip_height - 26.0f) * 0.5f, scroll_btn_w, 26.0f,
            m.button_radius, 12.0f, 0u, p.button_hover_bg,
            scroll_off > 0 ? p.icon : p.icon_disabled, scroll_off > 0, true);
        tab_x += scroll_btn_w + 4.0f;
      } else {
        fTabScrollLeftBtn.apply({.visible = false});
      }

      const std::size_t shown_regular =
          std::min(regular_count - scroll_off, visible_regular);
      const float raw_tab_w =
          shown_regular > 0
              ? (avail_regular_w -
                 m.tab_gap *
                     static_cast<float>(shown_regular > 1 ? shown_regular - 1
                                                          : 0)) /
                    static_cast<float>(shown_regular)
              : m.tab_max_width;
      const float tab_w =
          std::clamp(raw_tab_w, m.tab_min_width, m.tab_max_width);

      std::size_t reg_idx = 0;
      for (std::size_t i = 0; i < tab_count; ++i) {
        const tab &one = state.tabs[i];
        if (one.pinned)
          continue;
        const bool in_window =
            reg_idx >= scroll_off && reg_idx < scroll_off + visible_regular;
        ++reg_idx;
        if (!in_window) {
          fTabs[i]->hide();
          continue;
        }
        const bool selected = (one.id == state.active_tab);
        if (selected)
          fActiveTabSlot = i;
        const bool next_selected =
            (i + 1 < tab_count) && (state.tabs[i + 1].id == state.active_tab);
        const bool draw_sep = !selected && !next_selected;
        fTabs[i]->configure(sink, p, m, one, favicon_for(one.id), selected,
                            draw_sep, tab_x, m.tab_margin_y, tab_w,
                            m.tab_height);
        if ((state.forced_preview_tab && *state.forced_preview_tab == one.id) ||
            (!selected && fTabs[i]->fState.hovered()))
          preview_slot = i;
        tab_x += tab_w + m.tab_gap;
      }
      for (std::size_t i = tab_count; i < fTabs.size(); ++i)
        fTabs[i]->hide();

      if (overflow) {
        tab_x += 4.0f;
        fTabScrollRightBtn.configure(
            sink, scroll_tabs{+1}, tab_x,
            (m.tab_strip_height - 26.0f) * 0.5f, scroll_btn_w, 26.0f,
            m.button_radius, 12.0f, 0u, p.button_hover_bg,
            scroll_off < max_scroll ? p.icon : p.icon_disabled,
            scroll_off < max_scroll, true);
        tab_x += scroll_btn_w + 4.0f;
      } else {
        fTabScrollRightBtn.apply({.visible = false});
      }

      fNewTabBtn.configure(sink, new_tab{},
                           tab_x + (m.curved_tabs ? 12.0f : 4.0f),
                           (m.tab_strip_height - new_tab_btn_size) * 0.5f,
                           new_tab_btn_size, new_tab_btn_size, m.button_radius,
                           13.5f, 0u, p.button_hover_bg, p.icon_dim, true, true);
    } else {
      for (auto &t : fTabs)
        t->hide();
      fTabScrollLeftBtn.apply({.visible = false});
      fTabScrollRightBtn.apply({.visible = false});
      fNewTabBtn.apply({.visible = false});
    }

    // 2. NavBar.
    const float nav_y = tab_strip_h;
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

    // In Firefox 136+ Vertical Tabs mode, the Sidebar toggle sits on the far left
    // of NavBar and CSD window controls move inline to the far right of NavBar.
    if (state.vertical_tabs) {
      fSidebarBtn.set_shape(icons::sidebar(state.sidebar_expanded));
      fSidebarBtn.configure(
          sink, toggle_sidebar{}, left_x, btn_y, m.button_size, m.button_size,
          m.button_radius, 15.0f,
          state.sidebar_expanded ? p.button_hover_bg : 0u, p.button_hover_bg,
          p.icon, true, true);
      left_x += m.button_size + 6.0f;
    }

    const bool can_back = active && active->can_go_back();
    const bool can_forward = active && active->can_go_forward();
    const request reload_action =
        loading_now ? request{stop_load{}} : request{reload_tab{}};
    if (m.keyhole_back) {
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
      fReloadBtn.configure(sink, reload_action, left_x, btn_y, m.button_size,
                           m.button_size, m.button_radius,
                           loading_now ? 11.0f : 14.0f, 0u, p.button_hover_bg,
                           p.icon, true, true);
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
      fReloadBtn.configure(sink, reload_action, left_x, btn_y, m.button_size,
                           m.button_size, m.button_radius,
                           loading_now ? 11.5f : 15.0f, 0u, p.button_hover_bg,
                           p.icon, true, true);
      left_x += m.button_size + 10.0f;
    }

    // Right toolbar buttons (+ CSD window buttons in Vertical Tabs mode).
    float right_x = width - 8.0f;
    if (state.vertical_tabs) {
      const float nav_win_h = 30.0f;
      const float nav_win_y = nav_y + (m.navbar_height - nav_win_h) * 0.5f;
      fWinMinBtn.configure(sink, window_minimize{}, win_x0, nav_win_y,
                           win_btn_w, nav_win_h, m.button_radius, 12.0f, 0u,
                           p.button_hover_bg, p.icon_dim, true, true);
      fWinMaxBtn.configure(sink, window_maximize{}, win_x0 + win_btn_w,
                           nav_win_y, win_btn_w, nav_win_h, m.button_radius,
                           12.0f, 0u, p.button_hover_bg, p.icon_dim, true, true);
      fWinCloseBtn.configure(sink, window_close{}, win_x0 + win_btn_w * 2.0f,
                             nav_win_y, win_btn_w, nav_win_h, m.button_radius,
                             12.0f, 0u, p.close_hover_bg, p.icon_dim, true,
                             true);
      right_x = win_x0 - 8.0f;
    }

    right_x -= m.button_size;
    fMenuBtn.configure(sink, toggle_app_menu{}, right_x, btn_y, m.button_size,
                       m.button_size, m.button_radius, 15.0f,
                       state.app_menu_open ? p.button_hover_bg : 0u,
                       p.button_hover_bg, p.icon, true, true);
    if (!state.vertical_tabs) {
      right_x -= m.button_size + btn_gap;
      fSidebarBtn.set_shape(icons::sidebar(state.sidebar_open));
      fSidebarBtn.configure(sink, toggle_sidebar{}, right_x, btn_y,
                            m.button_size, m.button_size, m.button_radius,
                            15.0f, state.sidebar_open ? p.button_hover_bg : 0u,
                            p.button_hover_bg, p.icon, true, true);
    }
    right_x -= m.button_size + btn_gap;
    const float downloads_btn_x = right_x;
    bool any_dl_active = false;
    for (const auto &d : state.downloads)
      if (d.in_progress)
        any_dl_active = true;
    fDownloadsBtn.configure(
        sink, toggle_downloads_popup{}, right_x, btn_y, m.button_size,
        m.button_size, m.button_radius, 15.0f,
        state.downloads_popup_open ? p.button_hover_bg : 0u, p.button_hover_bg,
        (state.downloads_popup_open || any_dl_active) ? p.accent : p.icon_dim,
        true, true);

    const float urlbar_y = nav_y + (m.navbar_height - m.urlbar_height) * 0.5f;
    const float urlbar_cy = urlbar_y + m.urlbar_height * 0.5f;

    // Optional Australis separate Search Bar.
    float urlbar_right_edge = right_x - 10.0f;
    if (m.separate_search_bar && width >= 680.0f) {
      const float search_w = 210.0f;
      const float search_x = right_x - 10.0f - search_w;
      urlbar_right_edge = search_x - 8.0f;
      fSearchBox.setColour(p.urlbar_bg);
      fSearchBox.apply(
          {.anchor = scene::anchor::kTopLeft,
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

    // Unified Firefox Urlbar (with Megabar focus ring & domain emphasis).
    const bool urlbar_active = state.urlbar_open || fUrlInput.fState.focused();
    const float urlbar_x = left_x;
    const float urlbar_w = std::max(180.0f, urlbar_right_edge - urlbar_x);
    fUrlbarBox.setColour(urlbar_active ? p.popup_bg : p.urlbar_bg);
    fUrlbarBox.apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = urlbar_x,
         .y = urlbar_y,
         .width = urlbar_w,
         .height = m.urlbar_height,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.urlbar_radius,
         .border = scene::Border{
             .colour = urlbar_active ? p.urlbar_focus_border : p.urlbar_border,
             .width = urlbar_active ? 2.0f : 1.0f},
         .visible = true});

    const float id_btn_h = m.urlbar_height - 6.0f;
    const float id_btn_y = urlbar_y + 3.0f;
    fShieldBtn.configure(
        sink, toggle_identity_popup{}, urlbar_x + 3.0f, id_btn_y, 24.0f,
        id_btn_h, m.button_radius, 14.5f,
        state.identity_popup_open ? p.button_hover_bg : 0u, p.button_hover_bg,
        p.icon_dim, true, !m.separate_search_bar);
    const float lock_btn_x =
        m.separate_search_bar ? (urlbar_x + 3.0f) : (urlbar_x + 27.0f);
    const float sep_x =
        m.separate_search_bar ? (urlbar_x + 30.0f) : (urlbar_x + 54.0f);
    fLockBtn.configure(
        sink, toggle_identity_popup{}, lock_btn_x, id_btn_y, 24.0f, id_btn_h,
        m.button_radius, 14.0f,
        state.identity_popup_open ? p.button_hover_bg : 0u, p.button_hover_bg,
        active && active->secure ? p.icon_dim : p.text_muted, true, true);
    fIdentitySep.setColour(p.tab_separator);
    fIdentitySep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = sep_x,
                        .y = urlbar_y + 6.0f,
                        .width = 1.0f,
                        .height = m.urlbar_height - 12.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = true});

    // Urlbar right-side page actions (+ Firefox Container badge when active).
    const float action_size = m.urlbar_height - 6.0f;
    float action_x = urlbar_x + urlbar_w - action_size - 4.0f;
    const bool bookmarked = active && active->bookmarked;
    fStarBtn.set_shape(icons::star(bookmarked, m.nova_icons));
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

    if (active && active->container != tab_container::none && !urlbar_active) {
      const std::string cname(container_name(active->container));
      const colour ccol = container_colour(active->container);
      const float cw = measure_ui_text(cname, 11.5f) + 18.0f;
      action_x -= cw + 6.0f;
      fContainerBadge.configure(
          sink, cycle_tab_container{active->id}, cname, 11.5f, action_x,
          urlbar_y + 4.0f, cw, m.urlbar_height - 8.0f, m.button_radius, 0u,
          p.button_hover_bg, ccol,
          scene::Border{.colour = ccol, .width = 1.0f}, true);
    } else {
      fContainerBadge.apply({.visible = false});
    }

    const std::string active_url = active ? active->url : std::string{};
    if (fSyncedTab != state.active_tab || fSyncedUrl != active_url) {
      fUrlInput.setText(active_url);
      fSyncedTab = state.active_tab;
      fSyncedUrl = active_url;
    }
    const float input_x = sep_x + 6.0f;
    const float input_w = std::max(80.0f, action_x - 6.0f - input_x);

    // Unfocused: domain-highlighted read-only view; Focused: editable TextArea.
    fUrlDisplay.configure(sink, active_url, m.font_url, p.text, p.text_muted,
                          input_x, urlbar_y, input_w, m.urlbar_height,
                          !urlbar_active);
    widgets::Theme url_theme{};
    url_theme.fSurface = urlbar_active ? p.popup_bg : p.urlbar_bg;
    url_theme.fText = p.text;
    url_theme.fTextDim = p.text_dim;
    url_theme.fTextFaint = p.text_muted;
    url_theme.fAccent = p.accent;
    url_theme.fCorner = 0.0f;
    url_theme.fFontSize = m.font_url;
    url_theme.fPaddingX = 6.0f;
    fUrlInput.setTheme(url_theme);
    fUrlInput.setFontSize(m.font_url);
    fUrlInput.apply({.anchor = scene::anchor::kTopLeft,
                     .x = input_x,
                     .y = textarea_top_for_center(urlbar_cy, m.font_url),
                     .width = input_w,
                     .relativeSize = scene::axes::kNone,
                     .background = 0u,
                     .visible = urlbar_active});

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
        const float text_w = measure_ui_text(bm.title, m.font_small);
        const float bw = std::clamp(text_w + 36.0f, 64.0f, 220.0f);
        if (bx + bw > width - 8.0f) {
          fBookmarkNodes[i]->hide();
          continue;
        }
        fBookmarkNodes[i]->configure(sink, p, m, bm, bx, by, bw, bh);
        bx += bw + 4.0f;
      }
      for (std::size_t i = state.bookmarks.size(); i < fBookmarkNodes.size();
           ++i)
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

    // 4. Firefox 136+ Revamped Sidebar (Vertical Tabs Rail + Optional Panel).
    float left_chrome_w = 0.0f;
    const float vert_w =
        state.vertical_tabs ? (state.sidebar_expanded ? 236.0f : 50.0f) : 0.0f;
    fVertBg.setColour(p.frame_bg);
    fVertBg.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 0.0f,
                   .y = content_y,
                   .width = vert_w,
                   .height = height - content_y,
                   .relativeSize = scene::axes::kNone,
                   .visible = state.vertical_tabs});
    fVertSep.setColour(p.chrome_separator);
    fVertSep.apply({.anchor = scene::anchor::kTopLeft,
                    .x = vert_w - 1.0f,
                    .y = content_y,
                    .width = 1.0f,
                    .height = height - content_y,
                    .relativeSize = scene::axes::kNone,
                    .visible = state.vertical_tabs});

    while (fVertTabs.size() < tab_count)
      fVertTabs.push_back(std::make_unique<vertical_tab_node>());

    if (state.vertical_tabs) {
      const float tools_h = state.sidebar_expanded ? 46.0f : 152.0f;
      const float tools_top = height - tools_h;
      float vy = content_y + 8.0f;

      // Pinned tabs grid at top of Vertical Tabs sidebar.
      float px = 7.0f;
      bool any_pinned = false;
      for (std::size_t i = 0; i < tab_count; ++i) {
        const tab &one = state.tabs[i];
        if (!one.pinned)
          continue;
        any_pinned = true;
        const bool selected = (one.id == state.active_tab);
        const float tile = 36.0f;
        if (state.sidebar_expanded && px + tile > vert_w - 7.0f) {
          px = 7.0f;
          vy += tile + 4.0f;
        }
        fVertTabs[i]->configure(sink, p, m, one, favicon_for(one.id), selected,
                                state.sidebar_expanded, true, px, vy, tile,
                                tile);
        if (state.sidebar_expanded)
          px += tile + 6.0f;
        else
          vy += tile + 4.0f;
      }
      if (any_pinned) {
        if (state.sidebar_expanded)
          vy += 40.0f;
        fVertPinSep.setColour(p.popup_separator);
        fVertPinSep.apply({.anchor = scene::anchor::kTopLeft,
                           .x = 10.0f,
                           .y = vy + 2.0f,
                           .width = vert_w - 20.0f,
                           .height = 1.0f,
                           .relativeSize = scene::axes::kNone,
                           .visible = true});
        vy += 9.0f;
      } else {
        fVertPinSep.apply({.visible = false});
      }

      // Regular vertical tabs list.
      const float row_h = 34.0f;
      for (std::size_t i = 0; i < tab_count; ++i) {
        const tab &one = state.tabs[i];
        if (one.pinned)
          continue;
        if (vy + row_h > tools_top - 42.0f) {
          fVertTabs[i]->hide();
          continue;
        }
        const bool selected = (one.id == state.active_tab);
        fVertTabs[i]->configure(sink, p, m, one, favicon_for(one.id), selected,
                                state.sidebar_expanded, false, 7.0f, vy,
                                vert_w - 14.0f, row_h);
        vy += row_h + 3.0f;
      }
      for (std::size_t i = tab_count; i < fVertTabs.size(); ++i)
        fVertTabs[i]->hide();

      // "+ New tab" button below vertical tabs.
      if (state.sidebar_expanded) {
        fVertNewTabBtn.configure(sink, new_tab{}, "+  New tab", 12.5f, 7.0f,
                                 vy + 4.0f, vert_w - 14.0f, 32.0f,
                                 m.button_radius, 0u, p.tab_hover_bg,
                                 p.text_dim, std::nullopt, true);
        fVertNewTabIconBtn.apply({.visible = false});
      } else {
        fVertNewTabBtn.apply({.visible = false});
        fVertNewTabIconBtn.configure(sink, new_tab{}, 9.0f, vy + 4.0f, 32.0f,
                                     32.0f, m.button_radius, 13.5f, 0u,
                                     p.tab_hover_bg, p.icon_dim, true, true);
      }

      // Bottom Firefox 136+ Sidebar tools bar.
      fVertToolsSep.setColour(p.chrome_separator);
      fVertToolsSep.apply({.anchor = scene::anchor::kTopLeft,
                           .x = 8.0f,
                           .y = tools_top,
                           .width = vert_w - 16.0f,
                           .height = 1.0f,
                           .relativeSize = scene::axes::kNone,
                           .visible = true});
      const bool bm_open =
          state.active_sidebar_panel == sidebar_panel::bookmarks;
      const bool hist_open =
          state.active_sidebar_panel == sidebar_panel::history;
      if (state.sidebar_expanded) {
        const float ty = tools_top + 7.0f;
        fSideBookmarksBtn.configure(
            sink, set_sidebar_panel{sidebar_panel::bookmarks}, 10.0f, ty, 32.0f,
            32.0f, m.button_radius, 15.0f, bm_open ? p.button_checked_bg : 0u,
            p.button_hover_bg, bm_open ? p.accent : p.icon_dim, true, true);
        fSideHistoryBtn.configure(
            sink, set_sidebar_panel{sidebar_panel::history}, 46.0f, ty, 32.0f,
            32.0f, m.button_radius, 15.0f,
            hist_open ? p.button_checked_bg : 0u, p.button_hover_bg,
            hist_open ? p.accent : p.icon_dim, true, true);
        fSideTabsToggleBtn.configure(sink, toggle_vertical_tabs{}, 82.0f, ty,
                                     32.0f, 32.0f, m.button_radius, 15.0f, 0u,
                                     p.button_hover_bg, p.icon_dim, true, true);
        fSideSettingsBtn.configure(sink, open_settings{}, vert_w - 42.0f, ty,
                                   32.0f, 32.0f, m.button_radius, 15.0f, 0u,
                                   p.button_hover_bg, p.icon_dim, true, true);
      } else {
        const float tx = 9.0f;
        fSideBookmarksBtn.configure(
            sink, set_sidebar_panel{sidebar_panel::bookmarks}, tx,
            tools_top + 6.0f, 32.0f, 32.0f, m.button_radius, 15.0f,
            bm_open ? p.button_checked_bg : 0u, p.button_hover_bg,
            bm_open ? p.accent : p.icon_dim, true, true);
        fSideHistoryBtn.configure(
            sink, set_sidebar_panel{sidebar_panel::history}, tx,
            tools_top + 42.0f, 32.0f, 32.0f, m.button_radius, 15.0f,
            hist_open ? p.button_checked_bg : 0u, p.button_hover_bg,
            hist_open ? p.accent : p.icon_dim, true, true);
        fSideTabsToggleBtn.configure(sink, toggle_vertical_tabs{}, tx,
                                     tools_top + 78.0f, 32.0f, 32.0f,
                                     m.button_radius, 15.0f, 0u,
                                     p.button_hover_bg, p.icon_dim, true, true);
        fSideSettingsBtn.configure(sink, open_settings{}, tx,
                                   tools_top + 114.0f, 32.0f, 32.0f,
                                   m.button_radius, 15.0f, 0u,
                                   p.button_hover_bg, p.icon_dim, true, true);
      }
      left_chrome_w += vert_w;
    } else {
      for (auto &vt : fVertTabs)
        vt->hide();
      fVertPinSep.apply({.visible = false});
      fVertNewTabBtn.apply({.visible = false});
      fVertNewTabIconBtn.apply({.visible = false});
      fVertToolsSep.apply({.visible = false});
      fSideBookmarksBtn.apply({.visible = false});
      fSideHistoryBtn.apply({.visible = false});
      fSideTabsToggleBtn.apply({.visible = false});
      fSideSettingsBtn.apply({.visible = false});
    }

    // Secondary Sidebar Panel (Bookmarks or History).
    const bool show_panel = state.active_sidebar_panel != sidebar_panel::none;
    const float panel_w = show_panel ? 248.0f : 0.0f;
    const float panel_x = left_chrome_w;
    fPanelBg.setColour(p.toolbar_bg);
    fPanelBg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = panel_x,
                    .y = content_y,
                    .width = panel_w,
                    .height = height - content_y,
                    .relativeSize = scene::axes::kNone,
                    .visible = show_panel});
    fPanelSep.setColour(p.chrome_separator);
    fPanelSep.apply({.anchor = scene::anchor::kTopLeft,
                     .x = panel_x + panel_w - 1.0f,
                     .y = content_y,
                     .width = 1.0f,
                     .height = height - content_y,
                     .relativeSize = scene::axes::kNone,
                     .visible = show_panel});
    if (show_panel) {
      fPanelHeading.setText(
          state.active_sidebar_panel == sidebar_panel::bookmarks ? "Bookmarks"
                                                                 : "History");
      fPanelHeading.setColour(p.text);
      fPanelHeading.apply({.anchor = scene::anchor::kTopLeft,
                           .x = panel_x + 14.0f,
                           .y = content_y + 13.0f,
                           .visible = true});
      fPanelCloseBtn.configure(
          sink, set_sidebar_panel{sidebar_panel::none},
          panel_x + panel_w - 34.0f, content_y + 8.0f, 26.0f, 26.0f,
          m.button_radius, 10.0f, 0u, p.button_hover_bg, p.icon_dim, true,
          true);
      fPanelHeaderSep.setColour(p.chrome_separator);
      fPanelHeaderSep.apply({.anchor = scene::anchor::kTopLeft,
                             .x = panel_x,
                             .y = content_y + 42.0f,
                             .width = panel_w - 1.0f,
                             .height = 1.0f,
                             .relativeSize = scene::axes::kNone,
                             .visible = true});

      float row_y = content_y + 50.0f;
      std::size_t used = 0;
      if (state.active_sidebar_panel == sidebar_panel::bookmarks) {
        for (const auto &bm : state.bookmarks) {
          if (used >= fPanelRows.size() || row_y + 38.0f > height - 8.0f)
            break;
          fPanelRows[used++].configure(sink, p, m, bm.title, bm.url,
                                       panel_x + 8.0f, row_y, panel_w - 16.0f,
                                       38.0f);
          row_y += 40.0f;
        }
      } else {
        for (const auto &h : state.history_log) {
          if (used >= fPanelRows.size() || row_y + 38.0f > height - 8.0f)
            break;
          fPanelRows[used++].configure(sink, p, m, h.title, h.url,
                                       panel_x + 8.0f, row_y, panel_w - 16.0f,
                                       38.0f);
          row_y += 40.0f;
        }
      }
      for (std::size_t i = used; i < fPanelRows.size(); ++i)
        fPanelRows[i].hide();
      left_chrome_w += panel_w;
    } else {
      fPanelHeading.apply({.visible = false});
      fPanelCloseBtn.apply({.visible = false});
      fPanelHeaderSep.apply({.visible = false});
      for (auto &row : fPanelRows)
        row.hide();
    }

    // 5. BrowserViewport (live Chromium/CEF OSR surface with fallback card).
    const float vp_x = left_chrome_w;
    const float vp_w = std::max(120.0f, width - left_chrome_w);
    fViewportBg.setColour(p.viewport_bg);
    fViewportBg.apply({.anchor = scene::anchor::kTopLeft,
                       .x = vp_x,
                       .y = content_y,
                       .width = vp_w,
                       .height = content_h,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});

    const bool internal_view = is_internal_page(active_url);
    const bool can_consume_esc = !state.find.open && !state.app_menu_open &&
                                 !state.identity_popup_open &&
                                 !state.downloads_popup_open &&
                                 !state.context_menu.open() && !urlbar_active;
    bool got_new_frame = false;
    if (internal_view) {
      fViewport.apply({.visible = false});
    } else {
      got_new_frame =
          fViewport.sync_frame(eng, state.active_tab, state.active_cursor_type,
                               can_consume_esc, vp_x, content_y, vp_w,
                               content_h);
    }
    fAboutPage.configure(sink, state, p, m, active_url, vp_x, content_y, vp_w,
                         content_h);
    const bool show_placeholder = !internal_view && !fViewport.has_frame();

    const float card_w = std::min(620.0f, vp_w - 48.0f);
    const float card_h = 188.0f;
    const float card_x = vp_x + (vp_w - card_w) * 0.5f;
    const float card_y =
        content_y + std::max(32.0f, (content_h - card_h) * 0.38f);
    fCardBg.setColour(p.viewport_card_bg);
    fCardBg.apply({.anchor = scene::anchor::kTopLeft,
                   .x = card_x,
                   .y = card_y,
                   .width = card_w,
                   .height = card_h,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = m.popup_radius,
                   .border = scene::Border{.colour = p.viewport_card_border,
                                           .width = 1.0f},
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

    // 6. Firefox FindBar (Ctrl+F).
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
      fFindInputBox.apply(
          {.anchor = scene::anchor::kTopLeft,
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

    // 7. Firefox StatusPanel.
    const bool has_status = !state.status_text.empty() && !state.find.open;
    const float status_h = 22.0f;
    const float status_w = std::min(
        vp_w * 0.65f,
        std::max(180.0f, measure_ui_text(state.status_text, 11.5f) + 20.0f));
    fStatusBox.setColour(p.status_bg);
    fStatusBox.apply(
        {.anchor = scene::anchor::kBottomLeft,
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

    // 8. Firefox Tab Hover Preview card.
    const bool show_preview = show_horiz_tabs && preview_slot.has_value() &&
                              !state.app_menu_open && !urlbar_active &&
                              !state.context_menu.open();
    if (show_preview) {
      const std::size_t slot = *preview_slot;
      const tab &ptab = state.tabs[slot];
      const float pw = 280.0f;
      const float ph = 64.0f;
      const float anchor_x = fTabs[slot]->fState.fX;
      const float px = std::clamp(anchor_x, 8.0f, std::max(8.0f, width - pw - 8.0f));
      const float py = m.tab_strip_height + 2.0f;
      fPreviewCard.setColour(p.popup_bg);
      fPreviewCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = px,
           .y = py,
           .width = pw,
           .height = ph,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x50000000u, .offsetY = 4.0f},
           .visible = true});
      fPreviewFavicon.configure(favicon_for(ptab.id), p.icon,
                                scene::anchor::kTopLeft, scene::anchor::kCentre,
                                px + 20.0f, py + 22.0f, 16.0f, true);
      fPreviewTitle.setText(ptab.title.empty() ? "New Tab" : ptab.title);
      fPreviewTitle.setColour(p.text);
      fPreviewTitle.apply({.anchor = scene::anchor::kTopLeft,
                           .x = px + 36.0f,
                           .y = py + 13.0f,
                           .maxWidth = pw - 48.0f,
                           .visible = true});
      fPreviewLock.setColour(p.icon_dim);
      fPreviewLock.apply({.anchor = scene::anchor::kTopLeft,
                          .origin = scene::anchor::kCentre,
                          .x = px + 42.0f,
                          .y = py + 44.0f,
                          .width = 11.5f,
                          .height = 11.5f,
                          .relativeSize = scene::axes::kNone,
                          .visible = ptab.secure});
      const url_parts parts = split_url_domain(ptab.url);
      fPreviewHost.setText(parts.host.empty() ? ptab.url
                                              : std::string(parts.host));
      fPreviewHost.setColour(p.text_muted);
      fPreviewHost.apply({.anchor = scene::anchor::kTopLeft,
                          .x = px + (ptab.secure ? 52.0f : 36.0f),
                          .y = py + 37.0f,
                          .maxWidth = pw - 64.0f,
                          .visible = true});
    } else {
      fPreviewCard.apply({.visible = false});
      fPreviewFavicon.configure(nullptr, 0u, scene::anchor::kTopLeft,
                                scene::anchor::kTopLeft, 0.0f, 0.0f, 0.0f,
                                false);
      fPreviewTitle.apply({.visible = false});
      fPreviewLock.apply({.visible = false});
      fPreviewHost.apply({.visible = false});
    }

    // 9. Dismiss backdrop for active overlays.
    const bool any_overlay = state.app_menu_open || state.identity_popup_open ||
                             state.downloads_popup_open ||
                             state.context_menu.open() || urlbar_active;
    const float shade_y =
        (urlbar_active && !state.app_menu_open && !state.identity_popup_open &&
         !state.downloads_popup_open && !state.context_menu.open())
            ? (nav_y + m.navbar_height)
            : 0.0f;
    fDismissShade.configure(sink, close_popups{}, 0.0f, shade_y, width,
                            std::max(0.0f, height - shade_y), any_overlay);

    // 9b. Site Identity & Tracking Protection popup (shield / lock click).
    if (state.identity_popup_open) {
      const float iw = 356.0f;
      const float ih = 216.0f;
      const float ix = std::clamp(urlbar_x, 8.0f, std::max(8.0f, width - iw - 8.0f));
      const float iy = urlbar_y + m.urlbar_height + 4.0f;
      const url_parts parts = split_url_domain(active_url);
      const std::string host_str =
          internal_view
              ? "Progressive Browser"
              : (parts.host.empty() ? active_url : std::string(parts.host));
      fIdentityCard.setColour(p.popup_bg);
      fIdentityCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = ix,
           .y = iy,
           .width = iw,
           .height = ih,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
           .visible = true});
      fIdentityHost.setText(host_str);
      fIdentityHost.setColour(p.text);
      fIdentityHost.apply({.anchor = scene::anchor::kTopLeft,
                           .x = ix + 16.0f,
                           .y = iy + 14.0f,
                           .maxWidth = iw - 32.0f,
                           .visible = true});
      fIdentityStatus.setText(
          internal_view
              ? "Internal native browser page (skiff / C++26)"
              : (active && active->secure ? "Connection secure (HTTPS)"
                                          : "Connection not secure (HTTP)"));
      fIdentityStatus.setColour(active && active->secure ? p.accent
                                                         : p.text_muted);
      fIdentityStatus.apply({.anchor = scene::anchor::kTopLeft,
                             .x = ix + 16.0f,
                             .y = iy + 36.0f,
                             .maxWidth = iw - 32.0f,
                             .visible = true});
      fIdentityPopupSep1.setColour(p.popup_separator);
      fIdentityPopupSep1.apply({.anchor = scene::anchor::kTopLeft,
                                .x = ix + 1.0f,
                                .y = iy + 62.0f,
                                .width = iw - 2.0f,
                                .height = 1.0f,
                                .relativeSize = scene::axes::kNone,
                                .visible = true});
      fIdentityProtTitle.setColour(p.text);
      fIdentityProtTitle.apply({.anchor = scene::anchor::kTopLeft,
                                .x = ix + 16.0f,
                                .y = iy + 72.0f,
                                .visible = true});
      fIdentityProtLine1.setText(
          std::string("Hyperlink auditing (<a ping>): ") +
          (state.prefs.block_hyperlink_auditing ? "Blocked" : "Allowed"));
      fIdentityProtLine1.setColour(p.text_dim);
      fIdentityProtLine1.apply({.anchor = scene::anchor::kTopLeft,
                                .x = ix + 16.0f,
                                .y = iy + 94.0f,
                                .maxWidth = iw - 32.0f,
                                .visible = true});
      fIdentityProtLine2.setText(
          std::string("Third-party cookies: ") +
          (state.prefs.block_third_party_cookies ? "Blocked" : "Allowed") +
          "  |  Pings: Off");
      fIdentityProtLine2.setColour(p.text_dim);
      fIdentityProtLine2.apply({.anchor = scene::anchor::kTopLeft,
                                .x = ix + 16.0f,
                                .y = iy + 114.0f,
                                .maxWidth = iw - 32.0f,
                                .visible = true});
      fIdentityPopupSep2.setColour(p.popup_separator);
      fIdentityPopupSep2.apply({.anchor = scene::anchor::kTopLeft,
                                .x = ix + 1.0f,
                                .y = iy + 140.0f,
                                .width = iw - 2.0f,
                                .height = 1.0f,
                                .relativeSize = scene::axes::kNone,
                                .visible = true});
      fIdentityProfileLine.setText(
          state.ephemeral_mode
              ? "Profile: Ephemeral RAM-only (--ephemeral)"
              : (state.engine_persistent ? "Profile: Persistent on disk"
                                         : "Profile: Prefs on disk, RAM cache"));
      fIdentityProfileLine.setColour(p.text_muted);
      fIdentityProfileLine.apply({.anchor = scene::anchor::kTopLeft,
                                  .x = ix + 16.0f,
                                  .y = iy + 150.0f,
                                  .maxWidth = iw - 32.0f,
                                  .visible = true});
      fIdentitySettingsRow.configure(sink, p, m,
                                     "Protection & Profile Settings...", "",
                                     open_settings{}, ix + 6.0f, iy + 174.0f,
                                     iw - 12.0f, 32.0f);
    } else {
      fIdentityCard.apply({.visible = false});
      fIdentityHost.apply({.visible = false});
      fIdentityStatus.apply({.visible = false});
      fIdentityPopupSep1.apply({.visible = false});
      fIdentityProtTitle.apply({.visible = false});
      fIdentityProtLine1.apply({.visible = false});
      fIdentityProtLine2.apply({.visible = false});
      fIdentityPopupSep2.apply({.visible = false});
      fIdentityProfileLine.apply({.visible = false});
      fIdentitySettingsRow.hide();
    }

    // 9c. Native Firefox Downloads popup panel (Ctrl+J / toolbar button).
    if (state.downloads_popup_open) {
      const float dw = 352.0f;
      const std::size_t show_n =
          std::min<std::size_t>(state.downloads.size(), fDownloadRows.size());
      const float dh =
          show_n == 0 ? 128.0f : (56.0f + static_cast<float>(show_n) * 56.0f);
      const float dx = std::clamp(downloads_btn_x + m.button_size - dw, 8.0f,
                                  std::max(8.0f, width - dw - 8.0f));
      const float dy = nav_y + m.navbar_height + 2.0f;
      fDownloadsCard.setColour(p.popup_bg);
      fDownloadsCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = dx,
           .y = dy,
           .width = dw,
           .height = dh,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
           .visible = true});
      fDownloadsHeader.setColour(p.text);
      fDownloadsHeader.apply({.anchor = scene::anchor::kTopLeft,
                              .x = dx + 16.0f,
                              .y = dy + 13.0f,
                              .visible = true});
      fDownloadsDirHint.setColour(p.text_muted);
      fDownloadsDirHint.apply({.anchor = scene::anchor::kTopLeft,
                               .x = dx + dw - 104.0f,
                               .y = dy + 15.0f,
                               .visible = true});
      fDownloadsSep.setColour(p.popup_separator);
      fDownloadsSep.apply({.anchor = scene::anchor::kTopLeft,
                           .x = dx + 1.0f,
                           .y = dy + 42.0f,
                           .width = dw - 2.0f,
                           .height = 1.0f,
                           .relativeSize = scene::axes::kNone,
                           .visible = true});
      if (show_n == 0) {
        fDownloadsEmptyTitle.setColour(p.text);
        fDownloadsEmptyTitle.apply({.anchor = scene::anchor::kTopLeft,
                                    .x = dx + 16.0f,
                                    .y = dy + 58.0f,
                                    .visible = true});
        fDownloadsEmptyHint.setColour(p.text_muted);
        fDownloadsEmptyHint.apply({.anchor = scene::anchor::kTopLeft,
                                   .x = dx + 16.0f,
                                   .y = dy + 82.0f,
                                   .maxWidth = dw - 32.0f,
                                   .visible = true});
        for (auto &row : fDownloadRows)
          row.hide();
      } else {
        fDownloadsEmptyTitle.apply({.visible = false});
        fDownloadsEmptyHint.apply({.visible = false});
        for (std::size_t i = 0; i < fDownloadRows.size(); ++i) {
          if (i < show_n) {
            fDownloadRows[i].configure(
                p, m, state.downloads[i], dx + 10.0f,
                dy + 50.0f + static_cast<float>(i) * 54.0f, dw - 20.0f, 48.0f);
          } else {
            fDownloadRows[i].hide();
          }
        }
      }
    } else {
      fDownloadsCard.apply({.visible = false});
      fDownloadsHeader.apply({.visible = false});
      fDownloadsDirHint.apply({.visible = false});
      fDownloadsSep.apply({.visible = false});
      fDownloadsEmptyTitle.apply({.visible = false});
      fDownloadsEmptyHint.apply({.visible = false});
      for (auto &row : fDownloadRows)
        row.hide();
    }

    // 10. Firefox Megabar Urlbar results popup.
    if (urlbar_active && !state.app_menu_open && !state.context_menu.open()) {
      const std::string typed = fUrlInput.plainText();
      const std::string filter = (typed == active_url) ? std::string{} : typed;
      struct suggestion {
        nodes::IconShape icon;
        colour icon_col;
        std::string primary;
        std::string secondary;
        std::string badge;
        request action;
      };
      std::vector<suggestion> items;
      items.reserve(6);

      if (!typed.empty()) {
        const bool is_url = typed.find("://") != std::string::npos ||
                            typed.find('.') != std::string::npos;
        items.push_back(
            {is_url ? icons::globe() : icons::search_glass(), p.accent, typed,
             is_url ? "Visit" : "Search with DuckDuckGo", "Enter",
             navigate{typed}});
      }
      for (const tab &t : state.tabs) {
        if (items.size() >= 6)
          break;
        if (t.id == state.active_tab && filter.empty())
          continue;
        if (!contains_ci(t.title, filter) && !contains_ci(t.url, filter))
          continue;
        items.push_back({icons::tabs_icon(), p.accent, t.title, t.url,
                         "Switch to Tab", select_tab{t.id}});
      }
      for (const auto &bm : state.bookmarks) {
        if (items.size() >= 6)
          break;
        if (!contains_ci(bm.title, filter) && !contains_ci(bm.url, filter))
          continue;
        items.push_back({icons::star(true, m.nova_icons), p.accent, bm.title,
                         bm.url, "Bookmark", navigate{bm.url}});
      }
      for (const auto &h : state.history_log) {
        if (items.size() >= 6)
          break;
        if (!contains_ci(h.title, filter) && !contains_ci(h.url, filter))
          continue;
        items.push_back({icons::history(), p.icon_dim, h.title, h.url,
                         "History", navigate{h.url}});
      }

      const float row_h = 34.0f;
      const float mega_h =
          static_cast<float>(items.size()) * row_h + 14.0f;
      const float mega_y = urlbar_y + m.urlbar_height + 2.0f;
      fMegabarCard.setColour(p.popup_bg);
      fMegabarCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = urlbar_x,
           .y = mega_y,
           .width = urlbar_w,
           .height = mega_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.urlbar_focus_border,
                                   .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 6.0f},
           .visible = !items.empty()});
      fMegabarSep.setColour(p.popup_separator);
      fMegabarSep.apply({.anchor = scene::anchor::kTopLeft,
                         .x = urlbar_x + 10.0f,
                         .y = mega_y + 1.0f,
                         .width = urlbar_w - 20.0f,
                         .height = 1.0f,
                         .relativeSize = scene::axes::kNone,
                         .visible = false});
      for (std::size_t i = 0; i < fMegabarRows.size(); ++i) {
        if (i < items.size()) {
          fMegabarRows[i].configure(
              sink, p, m, std::move(items[i].icon), items[i].icon_col,
              std::move(items[i].primary), std::move(items[i].secondary),
              std::move(items[i].badge), i == 0, std::move(items[i].action),
              urlbar_x + 6.0f, mega_y + 7.0f + static_cast<float>(i) * row_h,
              urlbar_w - 12.0f, row_h);
        } else {
          fMegabarRows[i].hide();
        }
      }
    } else {
      fMegabarCard.apply({.visible = false});
      fMegabarSep.apply({.visible = false});
      for (auto &row : fMegabarRows)
        row.hide();
    }

    // 11. Native Firefox Context Menu (Tabs or Live Chromium Page).
    if (state.context_menu.open()) {
      struct ctx_item {
        bool sep = false;
        std::string label;
        std::string hint;
        std::optional<request> action;
        bool enabled = true;
      };
      std::vector<ctx_item> entries;
      if (state.context_menu.kind == context_menu_kind::tab) {
        const tab *target = state.find_tab(state.context_menu.target_tab);
        const tab_id tid =
            target ? target->id
                   : (active ? active->id : tab_id{1});
        const bool is_pinned = target && target->pinned;
        entries.push_back({false, "New Tab", "Ctrl+T", new_tab{}, true});
        entries.push_back({false, "Reload Tab", "Ctrl+R", reload_tab{}, true});
        entries.push_back(
            {false, "Duplicate Tab", "", duplicate_tab{tid}, true});
        entries.push_back(
            {false, is_pinned ? "Unpin Tab" : "Pin Tab", "", pin_tab{tid},
             true});
        entries.push_back(
            {false,
             "Container: " +
                 std::string(container_name(target ? target->container
                                                   : tab_container::none)),
             "Cycle", cycle_tab_container{tid}, true});
        entries.push_back({true, "", "", std::nullopt, false});
        entries.push_back(
            {false, "Move Tab Left", "", move_tab{tid, -1}, true});
        entries.push_back(
            {false, "Move Tab Right", "", move_tab{tid, +1}, true});
        entries.push_back(
            {false,
             state.vertical_tabs ? "Turn off Vertical Tabs"
                                 : "Turn on Vertical Tabs",
             "", toggle_vertical_tabs{}, true});
        entries.push_back({true, "", "", std::nullopt, false});
        entries.push_back({false, "Close Tab", "Ctrl+W", close_tab{tid},
                           state.tabs.size() > 1});
        entries.push_back({false, "Close Other Tabs", "",
                           close_other_tabs{tid}, state.tabs.size() > 1});
      } else {
        entries.push_back({false, "Back", "", go_back{}, can_back});
        entries.push_back({false, "Forward", "", go_forward{}, can_forward});
        entries.push_back({false, "Reload", "Ctrl+R", reload_tab{}, true});
        entries.push_back({true, "", "", std::nullopt, false});
        if (!state.context_menu.link_url.empty()) {
          entries.push_back({false, "Open Link in New Tab", "",
                             new_tab{state.context_menu.link_url}, true});
          entries.push_back({false, "Copy Link", "",
                             copy_text{state.context_menu.link_url}, true});
        }
        if (!state.context_menu.selection.empty()) {
          entries.push_back({false, "Copy", "Ctrl+C", page_copy{}, true});
        }
        if (state.context_menu.is_editable) {
          entries.push_back({false, "Paste", "Ctrl+V", page_paste{}, true});
        }
        entries.push_back(
            {false, "Select All", "Ctrl+A", page_select_all{}, true});
        entries.push_back({true, "", "", std::nullopt, false});
        entries.push_back({false,
                           bookmarked ? "Remove Bookmark" : "Bookmark Page", "",
                           toggle_bookmark{}, true});
        entries.push_back(
            {false, "Find in Page", "Ctrl+F", toggle_find{}, true});
      }

      const float cw = 236.0f;
      const float row_h = 30.0f;
      float ch = 12.0f;
      for (const auto &e : entries)
        ch += e.sep ? 9.0f : row_h;
      const float cx =
          std::clamp(state.context_menu.x, 6.0f, std::max(6.0f, width - cw - 6.0f));
      const float cy = std::clamp(state.context_menu.y, 6.0f,
                                  std::max(6.0f, height - ch - 6.0f));
      fCtxCard.setColour(p.popup_bg);
      fCtxCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = cx,
           .y = cy,
           .width = cw,
           .height = ch,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
           .visible = true});

      float ry = cy + 6.0f;
      std::size_t row_idx = 0;
      int sep_idx = 0;
      fCtxSep1.apply({.visible = false});
      fCtxSep2.apply({.visible = false});
      for (const auto &e : entries) {
        if (e.sep) {
          nodes::Box<> *sep_box =
              sep_idx == 0 ? &fCtxSep1 : (sep_idx == 1 ? &fCtxSep2 : nullptr);
          ++sep_idx;
          if (sep_box) {
            sep_box->setColour(p.popup_separator);
            sep_box->apply({.anchor = scene::anchor::kTopLeft,
                            .x = cx + 1.0f,
                            .y = ry + 4.0f,
                            .width = cw - 2.0f,
                            .height = 1.0f,
                            .relativeSize = scene::axes::kNone,
                            .visible = true});
          }
          ry += 9.0f;
          continue;
        }
        if (row_idx < fCtxRows.size()) {
          fCtxRows[row_idx++].configure(sink, p, m, e.label, e.hint, e.action,
                                        cx + 5.0f, ry, cw - 10.0f, row_h, false,
                                        e.enabled);
        }
        ry += row_h;
      }
      for (std::size_t i = row_idx; i < fCtxRows.size(); ++i)
        fCtxRows[i].hide();
    } else {
      fCtxCard.apply({.visible = false});
      fCtxSep1.apply({.visible = false});
      fCtxSep2.apply({.visible = false});
      for (auto &r : fCtxRows)
        r.hide();
    }

    // 12. Native Firefox AppMenu overlay (Vertical Tabs, Settings, Zoom, 4 Eras).
    const float menu_w = 290.0f;
    const float row_h = 31.0f;
    const float menu_h = row_h * 12.0f + 34.0f;
    const float menu_x = std::max(8.0f, width - menu_w - 8.0f);
    const float menu_y = nav_y + m.navbar_height + 2.0f;
    fMenuCard.setColour(p.popup_bg);
    fMenuCard.apply(
        {.anchor = scene::anchor::kTopLeft,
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
      ry += row_h;
      fMenuVerticalTabs.configure(
          sink, p, m, "Vertical Tabs", state.vertical_tabs ? "On" : "Off",
          toggle_vertical_tabs{}, rx, ry, rw, row_h, state.vertical_tabs);
      ry += row_h;
      fMenuSettings.configure(sink, p, m, "Settings", "about:preferences",
                              open_settings{}, rx, ry, rw, row_h);
      ry += row_h;
      fMenuAboutConfig.configure(sink, p, m, "Advanced Preferences",
                                 "about:config", open_about_config{}, rx, ry,
                                 rw, row_h);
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
      fMenuEraNova.configure(sink, p, m, "UI Era: Nova (2026)",
                             state.era == ui_era::nova ? "Active" : "",
                             set_era{ui_era::nova}, rx, ry, rw, row_h,
                             state.era == ui_era::nova);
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
      fMenuNewTab.hide();
      fMenuFind.hide();
      fMenuBookmarks.hide();
      fMenuVerticalTabs.hide();
      fMenuSettings.hide();
      fMenuAboutConfig.hide();
      fMenuSep1.apply({.visible = false});
      fMenuZoomLabel.apply({.visible = false});
      fMenuZoomOut.apply({.visible = false});
      fMenuZoomReset.apply({.visible = false});
      fMenuZoomIn.apply({.visible = false});
      fMenuSep2.apply({.visible = false});
      fMenuTheme.hide();
      fMenuEraProton.hide();
      fMenuEraNova.hide();
      fMenuEraPhoton.hide();
      fMenuEraAustralis.hide();
    }
    return got_new_frame || any_visual_update;
  }

  void forEachChild(auto &&f) {
    f(fFrameBg);
    f(fTabStripSep);
    f(fTabScrollLeftBtn);
    for (std::size_t i = 0; i < fTabs.size(); ++i)
      if (i != fActiveTabSlot)
        f(*fTabs[i]);
    if (fActiveTabSlot < fTabs.size())
      f(*fTabs[fActiveTabSlot]);
    f(fTabScrollRightBtn);
    f(fNewTabBtn);

    f(fNavBg);
    f(fWinMinBtn);
    f(fWinMaxBtn);
    f(fWinCloseBtn);
    f(fUrlbarBox);
    f(fShieldBtn);
    f(fLockBtn);
    f(fIdentitySep);
    f(fUrlDisplay);
    f(fUrlInput);
    f(fContainerBadge);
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

    f(fVertBg);
    f(fVertSep);
    f(fVertPinSep);
    for (auto &vt : fVertTabs)
      f(*vt);
    f(fVertNewTabBtn);
    f(fVertNewTabIconBtn);
    f(fVertToolsSep);
    f(fSideBookmarksBtn);
    f(fSideHistoryBtn);
    f(fSideTabsToggleBtn);
    f(fSideSettingsBtn);

    f(fPanelBg);
    f(fPanelSep);
    f(fPanelHeading);
    f(fPanelCloseBtn);
    f(fPanelHeaderSep);
    for (auto &row : fPanelRows)
      f(row);

    f(fViewportBg);
    f(fViewport);
    f(fAboutPage);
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

    f(fPreviewCard);
    f(fPreviewFavicon);
    f(fPreviewTitle);
    f(fPreviewLock);
    f(fPreviewHost);

    f(fDismissShade);

    f(fIdentityCard);
    f(fIdentityHost);
    f(fIdentityStatus);
    f(fIdentityPopupSep1);
    f(fIdentityProtTitle);
    f(fIdentityProtLine1);
    f(fIdentityProtLine2);
    f(fIdentityPopupSep2);
    f(fIdentityProfileLine);
    f(fIdentitySettingsRow);

    f(fDownloadsCard);
    f(fDownloadsHeader);
    f(fDownloadsDirHint);
    f(fDownloadsSep);
    f(fDownloadsEmptyTitle);
    f(fDownloadsEmptyHint);
    for (auto &row : fDownloadRows)
      f(row);

    f(fMegabarCard);
    f(fMegabarSep);
    for (auto &row : fMegabarRows)
      f(row);

    f(fCtxCard);
    f(fCtxSep1);
    f(fCtxSep2);
    for (auto &row : fCtxRows)
      f(row);

    f(fMenuCard);
    f(fMenuNewTab);
    f(fMenuFind);
    f(fMenuBookmarks);
    f(fMenuVerticalTabs);
    f(fMenuSettings);
    f(fMenuAboutConfig);
    f(fMenuSep1);
    f(fMenuZoomLabel);
    f(fMenuZoomOut);
    f(fMenuZoomReset);
    f(fMenuZoomIn);
    f(fMenuSep2);
    f(fMenuTheme);
    f(fMenuEraProton);
    f(fMenuEraNova);
    f(fMenuEraPhoton);
    f(fMenuEraAustralis);
  }
};

} // namespace pb::ui
