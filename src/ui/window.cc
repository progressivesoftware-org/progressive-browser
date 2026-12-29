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

// Reusable vertical scroll state + draggable Firefox scrollbar thumb &
// touch/finger content-drag scroll controller.
struct scroll_controller {
  float offset = 0.0f;
  float max_offset = 0.0f;
  float view_h = 0.0f;
  float content_h = 0.0f;
  bool dragging = false;
  bool touch_armed = false;
  bool touch_scrolling = false;
  float drag_start_y = 0.0f;
  float drag_start_off = 0.0f;
  float touch_last_y = 0.0f;

  bool update_extents(float view_height, float content_height) noexcept {
    const float prev = offset;
    view_h = std::max(1.0f, view_height);
    content_h = std::max(0.0f, content_height);
    max_offset = std::max(0.0f, content_h - view_h);
    offset = std::clamp(offset, 0.0f, max_offset);
    return std::fabs(offset - prev) > 0.05f;
  }

  void reset() noexcept {
    offset = 0.0f;
    dragging = false;
    touch_armed = false;
    touch_scrolling = false;
  }

  bool wheel(float dy, float step = 48.0f) noexcept {
    if (max_offset <= 0.5f)
      return false;
    const float next = std::clamp(offset - dy * step, 0.0f, max_offset);
    if (std::fabs(next - offset) < 0.05f)
      return false;
    offset = next;
    return true;
  }

  // Returns true only when grabbing the scrollbar thumb directly (absorbs down).
  // Otherwise arms touch/content drag-scroll without blocking child taps/clicks.
  bool begin_bar_drag(const skia::SkRect &bounds, float px, float py) noexcept {
    touch_armed = false;
    touch_scrolling = false;
    if (max_offset <= 0.5f)
      return false;
    if (px >= bounds.right() - 16.0f) {
      const float thumb_h = std::max(28.0f, view_h * (view_h / content_h));
      const float track = std::max(1.0f, view_h - thumb_h - 8.0f);
      const float thumb_top =
          bounds.top() + 4.0f + (offset / max_offset) * track;
      if (py < thumb_top || py > thumb_top + thumb_h) {
        const float frac = std::clamp(
            (py - bounds.top() - 4.0f - thumb_h * 0.5f) / track, 0.0f, 1.0f);
        offset = frac * max_offset;
      }
      dragging = true;
      drag_start_y = py;
      drag_start_off = offset;
      return true;
    }
    touch_armed = true;
    drag_start_y = py;
    touch_last_y = py;
    return false;
  }

  bool update_bar_drag(float py, bool *became_touch_scroll = nullptr) noexcept {
    if (became_touch_scroll)
      *became_touch_scroll = false;
    if (max_offset <= 0.5f)
      return false;
    if (dragging) {
      const float thumb_h = std::max(28.0f, view_h * (view_h / content_h));
      const float track = std::max(1.0f, view_h - thumb_h - 8.0f);
      const float delta = (py - drag_start_y) / track * max_offset;
      offset = std::clamp(drag_start_off + delta, 0.0f, max_offset);
      return true;
    }
    if (touch_armed) {
      if (!touch_scrolling && std::fabs(py - drag_start_y) >= 10.0f) {
        touch_scrolling = true;
        if (became_touch_scroll)
          *became_touch_scroll = true;
      }
      if (touch_scrolling) {
        const float dy = touch_last_y - py;
        touch_last_y = py;
        offset = std::clamp(offset + dy, 0.0f, max_offset);
        return true;
      }
    }
    return false;
  }

  bool finish_drag() noexcept {
    const bool was_active = dragging || touch_scrolling;
    dragging = false;
    touch_armed = false;
    touch_scrolling = false;
    return was_active;
  }

  void configure_thumb(nodes::Box<> &thumb, colour fg, float width,
                       bool visible) const {
    if (!visible || max_offset <= 0.5f) {
      thumb.apply({.visible = false});
      return;
    }
    const float thumb_h = std::max(28.0f, view_h * (view_h / content_h));
    const float track = std::max(1.0f, view_h - thumb_h - 8.0f);
    const float thumb_y = 4.0f + (offset / max_offset) * track;
    thumb.setColour(fg);
    thumb.apply({.anchor = scene::anchor::kTopLeft,
                 .x = std::max(0.0f, width - 8.0f),
                 .y = thumb_y,
                 .width = 5.0f,
                 .height = thumb_h,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 2.5f,
                 .visible = true});
  }
};

struct noop_submit {
  void operator()(std::string_view) const {}
};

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

struct downloads_dir_submit {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked && !text.empty())
      sink->asked->ask(set_downloads_dir{std::string(text)});
  }
};

struct homepage_submit {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked && !text.empty())
      sink->asked->ask(set_homepage_url{std::string(text)});
  }
};

struct proxy_server_submit {
  std::shared_ptr<text_sink> sink;
  void operator()(std::string_view text) const {
    if (sink && sink->asked)
      sink->asked->ask(set_proxy_server{std::string(text)});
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
                 float y, float width, float height, bool shown,
                 colour bg = 0u) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = bg,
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
  bool fHasJs = true;
  bool fTouchScrollViaWheel = false;
  bool fDragging = false;
  bool fTouchScrolling = false;
  int fTouchLastX = 0;
  int fTouchLastY = 0;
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
  // text input (UTF-8 / IME) on interactive JS engines; suppress on Zero-JS
  // pages so scrolling articles on Android does not pop the soft keyboard.
  [[nodiscard]] scene::Semantics semantics() const {
    if (!fHasJs)
      return scene::Semantics{};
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
                  bool can_consume_escape, bool has_js, bool touch_wheel_scroll,
                  float x, float y, float width, float height) {
    fEngine = eng;
    fCanConsumeEscape = can_consume_escape;
    fHasJs = has_js;
    fTouchScrollViaWheel = touch_wheel_scroll;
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
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    const int lx = static_cast<int>(at.x - fState.fBounds.left());
    const int ly = static_cast<int>(at.y - fState.fBounds.top());
    if (fDragging && fTouchScrollViaWheel) {
      if (!fTouchScrolling &&
          (std::abs(lx - fLastClickX) >= 10 || std::abs(ly - fLastClickY) >= 10)) {
        fTouchScrolling = true;
        // Cancel initial mouse press so Chromium scrolls instead of selecting text.
        fEngine->mouse_button(fTab, fLastClickX, fLastClickY, 1, true, 1);
      }
      if (fTouchScrolling) {
        const int dx = lx - fTouchLastX;
        const int dy = ly - fTouchLastY;
        fTouchLastX = lx;
        fTouchLastY = ly;
        if (dx != 0 || dy != 0)
          fEngine->mouse_wheel(fTab, lx, ly, dx * 3, dy * 3);
        reply.handle();
        return;
      }
    }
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
    fTouchLastX = lx;
    fTouchLastY = ly;
    fTouchScrolling = false;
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
    const bool was_touch_scroll = fTouchScrolling;
    if (at.button == 1 && fDragging) {
      fDragging = false;
      fTouchScrolling = false;
      reply.releasePointer();
    }
    if (!was_touch_scroll)
      fEngine->mouse_button(fTab, lx, ly, at.button, true, fClickCount);
    reply.handle();
  }

  void onPointer(scene::phase::target, const scene::pointer::cancel &,
                 scene::PointerReply &reply) {
    if (fDragging) {
      const bool was_touch_scroll = fTouchScrolling;
      fDragging = false;
      fTouchScrolling = false;
      reply.releasePointer();
      if (!was_touch_scroll && fEngine && fEngine->is_live())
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
                          press.key == keys::kA || press.key == keys::kTab))
      return;
    if (ctrl && !alt && !shift &&
        (press.key == keys::kT || press.key == keys::kW ||
         press.key == keys::kL || press.key == keys::kR ||
         press.key == keys::kF || press.key == keys::kJ ||
         press.key == keys::kQ || press.key == keys::kTab ||
         (press.key.code >= keys::k0.code && press.key.code <= keys::k9.code)))
      return;
    if (alt && !ctrl &&
        (press.key == keys::kLeft || press.key == keys::kRight ||
         press.key == keys::kHome))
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

struct callback_pill_button : scene::Node {
  nodes::Text fLabel{"", 12.0f, 0u, false};
  std::function<void()> fOnClick;

  [[nodiscard]] bool acceptsInput() const { return static_cast<bool>(fOnClick); }
  [[nodiscard]] bool hoverChangesAppearance() const {
    return static_cast<bool>(fOnClick);
  }
  [[nodiscard]] bool onClick(float, float) {
    if (fOnClick)
      fOnClick();
    return true;
  }

  void configure(std::function<void()> cb, std::string label, float font_size,
                 float x, float y, float width, float height, float radius,
                 colour bg, colour hover_bg, colour fg,
                 std::optional<scene::Border> border = std::nullopt,
                 bool visible = true) {
    fOnClick = std::move(cb);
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

// Swallows clicks inside modal SubDialog surface so the backdrop does not close it.
struct dialog_surface : scene::Node {
  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float, float) { return true; }
  void forEachChild(auto &&) {}
};

// Scene box that renders both scene::Node::background and scene::Node::border
// (nodes::Box<> draws only its fill colour and skips Node::border).
struct bordered_box : scene::Node {
  void forEachChild(auto &&) {}
};

// Authentic Firefox in-content control contrast helpers (dark & light themes).
[[nodiscard]] constexpr colour ff_ctrl_border(bool dark) noexcept {
  return dark ? 0xFF8F8F9Du : 0xFF73737Fu;
}
[[nodiscard]] constexpr colour ff_input_border(bool dark) noexcept {
  return dark ? 0xFF6B6B78u : 0xFF8F8F9Du;
}
[[nodiscard]] constexpr colour ff_input_bg(bool dark) noexcept {
  return dark ? 0xFF2B2A33u : 0xFFFFFFFFu;
}
[[nodiscard]] constexpr colour ff_btn_bg(bool dark) noexcept {
  return dark ? 0xFF383842u : 0xFFEAEAEFu;
}
[[nodiscard]] constexpr colour ff_btn_hover(bool dark) noexcept {
  return dark ? 0xFF4A4A57u : 0xFFDCDCE2u;
}
[[nodiscard]] constexpr colour ff_primary_fg(bool dark) noexcept {
  return dark ? 0xFF15141Au : 0xFFFFFFFFu;
}
[[nodiscard]] inline int parse_port_text(std::string_view text) noexcept {
  while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
  int v = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
  if (ec != std::errc{} || end != text.data() + text.size() || v < 0)
    return 0;
  return std::clamp(v, 0, 65535);
}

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

// Authentic 1:1 classic Firefox about:preferences controls (flat document style,
// left-aligned checkboxes & radio buttons, <menulist> dropdowns, ETP cards).

struct ff_category_item : scene::Node {
  nodes::Box<> fAccentBar{0u};
  nodes::Icon fIcon{icons::settings(), 0u};
  nodes::Text fLabel{"", 14.5f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  ff_category_item() { fLabel.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, nodes::IconShape icon,
                 std::string label, bool selected, request action, float x,
                 float y, float width, float height = 44.0f) {
    fSink = sink;
    fAction = std::move(action);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = selected ? p.button_hover_bg : 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    fAccentBar.setColour(p.accent);
    fAccentBar.apply({.anchor = scene::anchor::kCentreLeft,
                      .origin = scene::anchor::kCentreLeft,
                      .x = 0.0f,
                      .y = 0.0f,
                      .width = 3.0f,
                      .height = height - 14.0f,
                      .relativeSize = scene::axes::kNone,
                      .cornerRadius = 1.5f,
                      .visible = selected});
    fIcon.setShape(std::move(icon));
    fIcon.setColour(selected ? p.accent : p.icon_dim);
    fIcon.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentre,
                 .x = 22.0f,
                 .y = 0.0f,
                 .width = 16.0f,
                 .height = 16.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fLabel.setText(std::move(label));
    fLabel.setColour(selected ? p.accent : p.text);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 40.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(40.0f, width - 48.0f),
                  .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fAccentBar);
    f(fIcon);
    f(fLabel);
  }
};

struct ff_checkbox_row : scene::Node {
  bordered_box fBox{};
  nodes::Icon fCheck{icons::checkmark(), 0u};
  nodes::Text fLabel{"", 13.5f, 0u, false};
  nodes::Text fDesc{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  ff_checkbox_row() {
    fLabel.setElided(true);
    fDesc.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, bool dark_scheme,
                 std::string label, std::string desc, bool checked,
                 request action, float x, float y, float width) {
    fSink = sink;
    fAction = std::move(action);
    const bool has_desc = !desc.empty();
    const float h = has_desc ? 42.0f : 28.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    fBox.apply({.anchor = scene::anchor::kTopLeft,
                .x = 4.0f,
                .y = 6.0f,
                .width = 16.0f,
                .height = 16.0f,
                .relativeSize = scene::axes::kNone,
                .cornerRadius = 3.0f,
                .background = checked ? p.accent : ff_input_bg(dark_scheme),
                .border = checked
                              ? std::optional<scene::Border>{}
                              : std::optional<scene::Border>{
                                    scene::Border{
                                        .colour = ff_ctrl_border(dark_scheme),
                                        .width = 1.5f}},
                .visible = true});
    fCheck.setColour(dark_scheme ? 0xFF0C0C0Du : 0xFFFFFFFFu);
    fCheck.apply({.anchor = scene::anchor::kTopLeft,
                  .origin = scene::anchor::kCentre,
                  .x = 12.0f,
                  .y = 14.0f,
                  .width = 11.0f,
                  .height = 11.0f,
                  .relativeSize = scene::axes::kNone,
                  .visible = checked});
    fLabel.setText(std::move(label));
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 28.0f,
                  .y = 5.0f,
                  .maxWidth = std::max(60.0f, width - 34.0f),
                  .visible = true});
    if (has_desc) {
      fDesc.setText(std::move(desc));
      fDesc.setColour(p.text_muted);
      fDesc.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 28.0f,
                   .y = 23.0f,
                   .maxWidth = std::max(60.0f, width - 34.0f),
                   .visible = true});
    } else {
      fDesc.apply({.visible = false});
    }
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fBox);
    f(fCheck);
    f(fLabel);
    f(fDesc);
  }
};

struct ff_radio_row : scene::Node {
  bordered_box fOuter{};
  nodes::Box<> fInner{0u};
  nodes::Text fLabel{"", 13.5f, 0u, false};
  nodes::Text fDesc{"", 12.0f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  ff_radio_row() {
    fLabel.setElided(true);
    fDesc.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, bool dark_scheme,
                 std::string label, std::string desc, bool selected,
                 request action, float x, float y, float width) {
    fSink = sink;
    fAction = std::move(action);
    const bool has_desc = !desc.empty();
    const float h = has_desc ? 42.0f : 28.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    fOuter.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 4.0f,
                  .y = 6.0f,
                  .width = 16.0f,
                  .height = 16.0f,
                  .relativeSize = scene::axes::kNone,
                  .cornerRadius = 8.0f,
                  .background = selected ? p.accent : ff_input_bg(dark_scheme),
                  .border = selected
                                ? std::optional<scene::Border>{}
                                : std::optional<scene::Border>{
                                      scene::Border{
                                          .colour = ff_ctrl_border(dark_scheme),
                                          .width = 1.5f}},
                  .visible = true});
    fInner.setColour(dark_scheme ? 0xFF0C0C0Du : 0xFFFFFFFFu);
    fInner.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 9.0f,
                  .y = 11.0f,
                  .width = 6.0f,
                  .height = 6.0f,
                  .relativeSize = scene::axes::kNone,
                  .cornerRadius = 3.0f,
                  .visible = selected});
    fLabel.setText(std::move(label));
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 28.0f,
                  .y = 5.0f,
                  .maxWidth = std::max(60.0f, width - 34.0f),
                  .visible = true});
    if (has_desc) {
      fDesc.setText(std::move(desc));
      fDesc.setColour(p.text_muted);
      fDesc.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 28.0f,
                   .y = 23.0f,
                   .maxWidth = std::max(60.0f, width - 34.0f),
                   .visible = true});
    } else {
      fDesc.apply({.visible = false});
    }
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fOuter);
    f(fInner);
    f(fLabel);
    f(fDesc);
  }
};

struct ff_dropdown_btn : scene::Node {
  nodes::Text fLabel{"", 13.0f, 0u, false};
  nodes::Icon fChevron{icons::arrow_down(), 0u};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  ff_dropdown_btn() { fLabel.setElided(true); }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, std::string value,
                 request action, float x, float y, float width,
                 float height = 30.0f) {
    fSink = sink;
    fAction = std::move(action);
    const bool dark = ((p.viewport_bg >> 16) & 0xFFu) < 0x80u;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = ff_btn_bg(dark),
                 .hoverBackground = ff_btn_hover(dark),
                 .border = scene::Border{.colour = ff_input_border(dark),
                                         .width = 1.0f},
                 .visible = true});
    fLabel.setText(std::move(value));
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kCentreLeft,
                  .origin = scene::anchor::kCentreLeft,
                  .x = 10.0f,
                  .y = 0.0f,
                  .maxWidth = std::max(30.0f, width - 30.0f),
                  .visible = true});
    fChevron.setColour(p.icon_dim);
    fChevron.apply({.anchor = scene::anchor::kCentreRight,
                    .origin = scene::anchor::kCentre,
                    .x = -14.0f,
                    .y = 0.0f,
                    .width = 11.0f,
                    .height = 11.0f,
                    .relativeSize = scene::axes::kNone,
                    .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fLabel);
    f(fChevron);
  }
};

// Authentic Firefox Enhanced Tracking Protection stacked radio card.
struct ff_etp_card : scene::Node {
  bordered_box fOuter{};
  nodes::Box<> fInner{0u};
  nodes::Text fTitle{"", 14.0f, 0u, true};
  nodes::Text fDesc{"", 12.5f, 0u, false};
  nodes::Text fBullets{"", 11.5f, 0u, false};
  requests *fSink = nullptr;
  std::optional<request> fAction;

  ff_etp_card() {
    fDesc.setElided(true);
    fBullets.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return fAction.has_value(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return fAction.has_value(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && fAction)
      fSink->ask(*fAction);
    return true;
  }

  void configure(requests *sink, const chrome_palette &p, bool dark_scheme,
                 std::string title, std::string desc, std::string bullets,
                 bool selected, request action, float x, float y, float width,
                 float height = 78.0f) {
    fSink = sink;
    fAction = std::move(action);
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = width,
         .height = height,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = 6.0f,
         .background = selected ? p.button_checked_bg : p.viewport_card_bg,
         .hoverBackground = p.button_hover_bg,
         .border = scene::Border{
             .colour = selected ? p.accent : p.viewport_card_border,
             .width = selected ? 2.0f : 1.0f},
         .visible = true});
    fOuter.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 14.0f,
                  .y = 14.0f,
                  .width = 16.0f,
                  .height = 16.0f,
                  .relativeSize = scene::axes::kNone,
                  .cornerRadius = 8.0f,
                  .background = selected ? p.accent : ff_input_bg(dark_scheme),
                  .border = selected
                                ? std::optional<scene::Border>{}
                                : std::optional<scene::Border>{
                                      scene::Border{
                                          .colour = ff_ctrl_border(dark_scheme),
                                          .width = 1.5f}},
                  .visible = true});
    fInner.setColour(dark_scheme ? 0xFF0C0C0Du : 0xFFFFFFFFu);
    fInner.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 19.0f,
                  .y = 19.0f,
                  .width = 6.0f,
                  .height = 6.0f,
                  .relativeSize = scene::axes::kNone,
                  .cornerRadius = 3.0f,
                  .visible = selected});
    fTitle.setText(std::move(title));
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 40.0f,
                  .y = 12.0f,
                  .maxWidth = std::max(80.0f, width - 54.0f),
                  .visible = true});
    fDesc.setText(std::move(desc));
    fDesc.setColour(p.text_dim);
    fDesc.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 40.0f,
                 .y = 33.0f,
                 .maxWidth = std::max(80.0f, width - 54.0f),
                 .visible = true});
    fBullets.setText(std::move(bullets));
    fBullets.setColour(p.text_muted);
    fBullets.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 40.0f,
                    .y = 53.0f,
                    .maxWidth = std::max(80.0f, width - 54.0f),
                    .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fOuter);
    f(fInner);
    f(fTitle);
    f(fDesc);
    f(fBullets);
  }
};

struct ff_perm_row : scene::Node {
  nodes::Text fName{"", 13.5f, 0u, false};
  nodes::Text fSub{"", 11.5f, 0u, false};
  text_pill_button fSettingsBtn{};
  nodes::Box<> fSep{0u};

  ff_perm_row() { fSub.setElided(true); }

  void configure(requests *sink, const chrome_palette &p, bool dark,
                 std::string name, std::string sub, request action, float x,
                 float y, float width) {
    constexpr float h = 46.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = true});
    fName.setText(std::move(name));
    fName.setColour(p.text);
    fName.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 4.0f,
                 .y = 6.0f,
                 .maxWidth = std::max(80.0f, width - 134.0f),
                 .visible = true});
    fSub.setText(std::move(sub));
    fSub.setColour(p.text_muted);
    fSub.apply({.anchor = scene::anchor::kTopLeft,
                .x = 4.0f,
                .y = 24.0f,
                .maxWidth = std::max(80.0f, width - 134.0f),
                .visible = true});
    fSettingsBtn.configure(
        sink, std::move(action), "Settings...", 12.5f, width - 112.0f, 8.0f,
        108.0f, 30.0f, 4.0f, ff_btn_bg(dark), ff_btn_hover(dark), p.text,
        scene::Border{.colour = ff_input_border(dark), .width = 1.0f}, true);
    fSep.setColour(p.chrome_separator);
    fSep.apply({.anchor = scene::anchor::kBottomLeft,
                .origin = scene::anchor::kBottomLeft,
                .x = 0.0f,
                .y = 0.0f,
                .width = width,
                .height = 1.0f,
                .relativeSize = scene::axes::kNone,
                .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fName);
    f(fSub);
    f(fSettingsBtn);
    f(fSep);
  }
};

struct ff_shortcut_row : scene::Node {
  nodes::Text fEngine{"", 13.0f, 0u, false};
  nodes::Text fKeyword{"", 12.5f, 0u, true};
  text_pill_button fBtn{};

  void configure(requests *sink, const chrome_palette &p, std::string engine,
                 std::string keyword, bool is_default, request action,
                 bool striped, float x, float y, float width) {
    constexpr float h = 34.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = striped ? p.viewport_card_bg : 0u,
                 .visible = true});
    fEngine.setText(std::move(engine));
    fEngine.setColour(p.text);
    fEngine.apply({.anchor = scene::anchor::kCentreLeft,
                   .origin = scene::anchor::kCentreLeft,
                   .x = 12.0f,
                   .y = 0.0f,
                   .visible = true});
    fKeyword.setText(std::move(keyword));
    fKeyword.setColour(p.accent);
    fKeyword.apply({.anchor = scene::anchor::kCentreLeft,
                    .origin = scene::anchor::kCentreLeft,
                    .x = width * 0.44f,
                    .y = 0.0f,
                    .visible = true});
    fBtn.configure(sink, std::move(action), is_default ? "Default" : "Set Default",
                   12.0f, width - 102.0f, 5.0f, 92.0f, 24.0f, 4.0f,
                   is_default ? p.button_checked_bg : p.button_hover_bg,
                   p.button_checked_bg, is_default ? p.accent : p.text,
                   std::nullopt, true);
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fEngine);
    f(fKeyword);
    f(fBtn);
  }
};

struct ff_search_result_row : scene::Node {
  nodes::Text fCat{"", 11.5f, 0u, true};
  nodes::Text fLabel{"", 13.0f, 0u, false};
  nodes::Text fVal{"", 12.0f, 0u, true};
  text_pill_button fActBtn{};
  text_pill_button fOpenBtn{};
  nodes::Box<> fSep{0u};

  ff_search_result_row() {
    fLabel.setElided(true);
    fVal.setElided(true);
  }

  void configure(requests *sink, const chrome_palette &p, std::string cat,
                 std::string label, std::string val, std::string act_lbl,
                 request act, std::string sec_key, float x, float y,
                 float width) {
    constexpr float h = 44.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = true});
    fCat.setText(std::move(cat));
    fCat.setColour(p.accent);
    fCat.apply({.anchor = scene::anchor::kTopLeft,
                .x = 4.0f,
                .y = 5.0f,
                .visible = true});
    fLabel.setText(std::move(label));
    fLabel.setColour(p.text);
    fLabel.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 4.0f,
                  .y = 21.0f,
                  .maxWidth = std::max(100.0f, width - 260.0f),
                  .visible = true});
    fVal.setText(std::move(val));
    fVal.setColour(p.text_dim);
    fVal.apply({.anchor = scene::anchor::kCentreLeft,
                .origin = scene::anchor::kCentreLeft,
                .x = width - 246.0f,
                .y = 0.0f,
                .maxWidth = 94.0f,
                .visible = true});
    fActBtn.configure(sink, std::move(act), std::move(act_lbl), 11.5f,
                      width - 146.0f, 8.0f, 76.0f, 26.0f, 4.0f,
                      p.button_hover_bg, p.button_checked_bg, p.text,
                      std::nullopt, true);
    fOpenBtn.configure(sink, set_prefs_section{std::move(sec_key)}, "Open",
                       11.5f, width - 64.0f, 8.0f, 60.0f, 26.0f, 4.0f, 0u,
                       p.button_hover_bg, p.accent,
                       scene::Border{.colour = p.viewport_card_border,
                                     .width = 1.0f},
                       true);
    fSep.setColour(p.chrome_separator);
    fSep.apply({.anchor = scene::anchor::kBottomLeft,
                .origin = scene::anchor::kBottomLeft,
                .x = 0.0f,
                .y = 0.0f,
                .width = width,
                .height = 1.0f,
                .relativeSize = scene::axes::kNone,
                .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fCat);
    f(fLabel);
    f(fVal);
    f(fActBtn);
    f(fOpenBtn);
    f(fSep);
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

struct container_manage_card : scene::Node {
  nodes::Box<> fSwatch{0u};
  nodes::Text fName{"", 14.0f, 0u, true};
  nodes::Text fMeta{"", 11.5f, 0u, false};
  text_pill_button fOpenBtn{};
  text_pill_button fClearBtn{};

  container_manage_card() { fMeta.setElided(true); }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, tab_container cont, int open_count,
                 bool ephemeral, const std::string &profile_dir, float x,
                 float y, float width, float height) {
    const colour ccol = container_colour(cont);
    const std::string cname(container_name(cont));
    const std::string ckey(container_key(cont));
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.popup_radius,
                 .background = p.viewport_card_bg,
                 .border = scene::Border{.colour = p.viewport_card_border,
                                         .width = 1.0f},
                 .visible = true});
    fSwatch.setColour(ccol);
    fSwatch.apply({.anchor = scene::anchor::kCentreLeft,
                   .origin = scene::anchor::kCentreLeft,
                   .x = 14.0f,
                   .y = 0.0f,
                   .width = 10.0f,
                   .height = height - 22.0f,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = 5.0f,
                   .visible = true});
    fName.setText(cname + "   (" + std::to_string(open_count) +
                  (open_count == 1 ? " open tab)" : " open tabs)"));
    fName.setColour(p.text);
    fName.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 34.0f,
                 .y = 11.0f,
                 .maxWidth = std::max(80.0f, width - 250.0f),
                 .visible = true});
    const std::string storage_desc =
        ephemeral
            ? "Isolated in-memory Chromium context (cleared on exit)"
            : ("Storage partition: " + profile_dir + "/engine/container-" +
               ckey);
    fMeta.setText(storage_desc);
    fMeta.setColour(p.text_muted);
    fMeta.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 34.0f,
                 .y = 33.0f,
                 .maxWidth = std::max(80.0f, width - 250.0f),
                 .visible = true});
    fOpenBtn.configure(sink, new_tab{"", cont}, "Open Tab", 12.0f,
                       width - 208.0f, (height - 30.0f) * 0.5f, 88.0f, 30.0f,
                       m.button_radius, p.button_checked_bg, p.button_hover_bg,
                       ccol, scene::Border{.colour = ccol, .width = 1.0f},
                       true);
    fClearBtn.configure(sink, clear_cookies{ckey}, "Clear Cookies", 12.0f,
                        width - 112.0f, (height - 30.0f) * 0.5f, 100.0f, 30.0f,
                        m.button_radius, p.button_hover_bg, p.close_hover_bg,
                        p.text, std::nullopt, true);
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fSwatch);
    f(fName);
    f(fMeta);
    f(fOpenBtn);
    f(fClearBtn);
  }
};

struct recent_activity_card : scene::Node {
  nodes::Icon fIcon{icons::history(), 0u};
  nodes::Text fTitle{"", 12.5f, 0u, true};
  nodes::Text fHost{"", 11.0f, 0u, false};
  requests *fSink = nullptr;
  std::string fUrl;

  recent_activity_card() {
    fTitle.setElided(true);
    fHost.setElided(true);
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
                 .cornerRadius = m.popup_radius,
                 .background = p.viewport_card_bg,
                 .hoverBackground = p.button_hover_bg,
                 .border = scene::Border{.colour = p.viewport_card_border,
                                         .width = 1.0f},
                 .visible = true});
    fIcon.setColour(p.icon_dim);
    fIcon.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentre,
                 .x = 20.0f,
                 .y = 0.0f,
                 .width = 14.0f,
                 .height = 14.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fTitle.setText(std::move(title));
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 36.0f,
                  .y = 9.0f,
                  .maxWidth = std::max(40.0f, width - 48.0f),
                  .visible = true});
    const url_parts parts = split_url_domain(fUrl);
    fHost.setText(parts.host.empty() ? fUrl : std::string(parts.host));
    fHost.setColour(p.text_muted);
    fHost.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 36.0f,
                 .y = 28.0f,
                 .maxWidth = std::max(40.0f, width - 48.0f),
                 .visible = true});
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIcon);
    f(fTitle);
    f(fHost);
  }
};

// Authentic 1:1 classic Firefox #categories left navigation sidebar (240px).
// ---- Firefox WebExtension UI Widgets (Toolbar Action, Live Popup, Add-on Card) ----

[[nodiscard]] inline colour parse_hex_colour(std::string_view hex,
                                             colour fallback) noexcept {
  if (!hex.empty() && hex.front() == '#')
    hex.remove_prefix(1);
  if (hex.size() != 6 && hex.size() != 3)
    return fallback;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::uint32_t r = 0, g = 0, b = 0;
  if (hex.size() == 3) {
    int a0 = nib(hex[0]), a1 = nib(hex[1]), a2 = nib(hex[2]);
    if (a0 < 0 || a1 < 0 || a2 < 0) return fallback;
    r = static_cast<std::uint32_t>(a0 * 17);
    g = static_cast<std::uint32_t>(a1 * 17);
    b = static_cast<std::uint32_t>(a2 * 17);
  } else {
    int h0 = nib(hex[0]), h1 = nib(hex[1]), h2 = nib(hex[2]), h3 = nib(hex[3]),
        h4 = nib(hex[4]), h5 = nib(hex[5]);
    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0 || h4 < 0 || h5 < 0)
      return fallback;
    r = static_cast<std::uint32_t>((h0 << 4) | h1);
    g = static_cast<std::uint32_t>((h2 << 4) | h3);
    b = static_cast<std::uint32_t>((h4 << 4) | h5);
  }
  return 0xFF000000u | (r << 16) | (g << 8) | b;
}

[[nodiscard]] inline std::string ext_monogram(std::string_view name) {
  std::string out;
  for (char c : name) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9')) {
      out.push_back(static_cast<char>(c >= 'a' && c <= 'z' ? (c - 'a' + 'A') : c));
      if (out.size() == 2)
        break;
    }
  }
  return out.empty() ? "EX" : out;
}

// Draws a decoded extension PNG icon bitmap when available.
struct ext_bitmap_view : scene::Node {
  skia::Sp<skia::SkImage> fImage;

  void configure(skia::Sp<skia::SkImage> image, scene::Anchor anchor,
                 scene::Anchor origin, float x, float y, float size,
                 bool visible) {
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
                 .visible = visible && (fImage != nullptr)});
  }

  template <class P> void drawSelf(P &p, float alpha) {
    if (fImage)
      p.image(fImage.get(), fState.fBounds, alpha);
  }

  void forEachChild(auto &&) {}
};

struct ext_toolbar_button : scene::Node {
  bordered_box fTile{};
  ext_bitmap_view fIconImg{};
  nodes::Text fMono{"", 10.5f, 0u, true};
  nodes::Box<> fBadgeBg{0u};
  nodes::Text fBadgeTxt{"", 8.5f, 0u, true};
  requests *fSink = nullptr;
  std::string fUuid;

  [[nodiscard]] bool acceptsInput() const { return !fUuid.empty(); }
  [[nodiscard]] bool hoverChangesAppearance() const { return !fUuid.empty(); }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink && !fUuid.empty())
      fSink->ask(activate_extension_action{fUuid});
    return true;
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, const extension_entry &ext,
                 skia::Sp<skia::SkImage> icon, bool active_popup, float x,
                 float y, float size) {
    fSink = sink;
    fUuid = ext.uuid;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = size,
                 .height = size,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.button_radius,
                 .background = active_popup ? p.button_hover_bg : 0u,
                 .hoverBackground = p.button_hover_bg,
                 .visible = true});
    const colour accent_bg = parse_hex_colour(ext.badge_color, p.accent);
    const bool has_icon = (icon != nullptr);
    fIconImg.configure(std::move(icon), scene::anchor::kCentre,
                       scene::anchor::kCentre, 0.0f, 0.0f, 18.0f, has_icon);
    fTile.apply({.anchor = scene::anchor::kCentre,
                 .origin = scene::anchor::kCentre,
                 .x = 0.0f,
                 .y = 0.0f,
                 .width = 20.0f,
                 .height = 20.0f,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 5.0f,
                 .background = p.button_checked_bg,
                 .border = scene::Border{.colour = accent_bg, .width = 1.0f},
                 .visible = !has_icon});
    fMono.setText(ext_monogram(ext.name));
    fMono.setColour(p.text);
    fMono.apply({.anchor = scene::anchor::kCentre,
                 .origin = scene::anchor::kCentre,
                 .x = 0.0f,
                 .y = 0.0f,
                 .visible = !has_icon});
    const bool has_badge = !ext.badge_text.empty();
    const float bw =
        has_badge ? std::clamp(measure_ui_text(ext.badge_text, 8.5f) + 6.0f,
                               12.0f, 24.0f)
                  : 0.0f;
    fBadgeBg.setColour(accent_bg);
    fBadgeBg.apply({.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -1.0f,
                    .y = -1.0f,
                    .width = bw,
                    .height = 11.0f,
                    .relativeSize = scene::axes::kNone,
                    .cornerRadius = 3.0f,
                    .visible = has_badge});
    fBadgeTxt.setText(ext.badge_text);
    fBadgeTxt.setColour(0xFFFFFFFFu);
    fBadgeTxt.apply({.anchor = scene::anchor::kBottomRight,
                     .origin = scene::anchor::kBottomRight,
                     .x = -3.0f,
                     .y = -1.0f,
                     .visible = has_badge});
  }

  void hide() {
    fUuid.clear();
    this->apply({.visible = false});
  }

  void forEachChild(auto &&f) {
    f(fTile);
    f(fIconImg);
    f(fMono);
    f(fBadgeBg);
    f(fBadgeTxt);
  }
};

struct ext_popup_surface : scene::Node {
  engine::live_backend *fEngine = nullptr;
  std::uint64_t fUploadedRev = 0;
  skia::Sp<skia::SkImage> fFrame;
  std::vector<std::uint8_t> fScratch;
  std::string fLastUuid;

  [[nodiscard]] bool acceptsInput() const {
    return fEngine != nullptr && fEngine->is_live();
  }
  [[nodiscard]] bool focusable() const { return acceptsInput(); }
  [[nodiscard]] bool takesFocusOnPress() const { return acceptsInput(); }
  [[nodiscard]] scene::Semantics semantics() const {
    return scene::Semantics{.fRole = scene::semantic_role::text_box{}};
  }

  bool sync_frame(engine::live_backend *eng, std::string_view uuid, float x,
                  float y, float width, float height, bool visible) {
    fEngine = eng;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .visible = visible});
    if (!visible || !fEngine || !fEngine->is_live()) {
      fFrame.reset();
      fUploadedRev = 0;
      fLastUuid.clear();
      return false;
    }
    if (fLastUuid != uuid) {
      fLastUuid = std::string(uuid);
      fUploadedRev = 0;
      fFrame.reset();
    }
    int fw = 0, fh = 0;
    if (fEngine->copy_extension_popup_if_newer(fUploadedRev, fScratch, fw, fh)) {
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
    fEngine->popup_mouse_move(static_cast<int>(at.x - fState.fBounds.left()),
                              static_cast<int>(at.y - fState.fBounds.top()),
                              false);
  }
  void onPointer(scene::phase::target, const scene::pointer::down &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    fEngine->popup_mouse_button(static_cast<int>(at.x - fState.fBounds.left()),
                                static_cast<int>(at.y - fState.fBounds.top()),
                                at.button, false, 1);
    reply.requestFocus();
    reply.handle();
  }
  void onPointer(scene::phase::target, const scene::pointer::up &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    fEngine->popup_mouse_button(static_cast<int>(at.x - fState.fBounds.left()),
                                static_cast<int>(at.y - fState.fBounds.top()),
                                at.button, true, 1);
    reply.handle();
  }
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    fEngine->popup_mouse_wheel(static_cast<int>(at.x - fState.fBounds.left()),
                               static_cast<int>(at.y - fState.fBounds.top()),
                               static_cast<int>(at.dx * 120.0f),
                               static_cast<int>(at.dy * 120.0f));
    reply.handle();
  }
  using Node::onKey;
  void onKey(scene::phase::target, const scene::key::down &press,
             scene::Reply &reply) {
    if (!fEngine || !fEngine->is_live())
      return;
    namespace keys = scene::keys;
    if (press.key == keys::kEscape)
      return;
    int vk = 0;
    if (press.key == keys::kEnter) vk = 0x0D;
    else if (press.key == keys::kBackspace) vk = 0x08;
    else if (press.key == keys::kTab) vk = 0x09;
    else if (press.key == keys::kSpace) vk = 0x20;
    if (vk != 0) {
      fEngine->popup_key(vk, 0u, true);
      fEngine->popup_key(vk, 0u, false);
      reply.handle();
    }
  }
  using Node::onText;
  void onText(scene::phase::target, const scene::text::commit &typed,
              scene::Reply &reply) {
    if (!fEngine || !fEngine->is_live() || typed.text.empty())
      return;
    fEngine->popup_text_commit(typed.text);
    reply.handle();
  }

  void forEachChild(auto &&) {}
};

struct ext_popup_panel : scene::Node {
  nodes::Text fTitle{"", 13.0f, 0u, true};
  chrome_button fCloseBtn{icons::close_small()};
  nodes::Box<> fHeaderSep{0u};
  ext_popup_surface fSurface{};

  [[nodiscard]] bool acceptsInput() const { return true; }
  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::down &,
                 scene::PointerReply &reply) {
    reply.handle();
  }

  bool sync_popup(requests *sink, engine::live_backend *eng,
                  const browser_state &state, const chrome_palette &p,
                  const chrome_metrics &m, float x, float y, float max_h) {
    const bool open = !state.active_ext_popup_uuid.empty();
    if (!open) {
      fSurface.sync_frame(eng, {}, 0, 0, 0, 0, false);
      this->apply({.visible = false});
      return false;
    }
    const float pw = 384.0f;
    const float header_h = 34.0f;
    const float ph = std::min(header_h + 462.0f, std::max(220.0f, max_h));
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = pw,
                 .height = ph,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.popup_radius,
                 .background = p.popup_bg,
                 .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
                 .shadow = scene::Shadow{.colour = 0x60000000u, .offsetY = 6.0f},
                 .visible = true});
    fTitle.setText(state.active_ext_popup_title.empty()
                       ? "Firefox Extension"
                       : state.active_ext_popup_title);
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 12.0f,
                  .y = 9.0f,
                  .maxWidth = pw - 48.0f,
                  .visible = true});
    fCloseBtn.configure(sink, close_extension_popup{}, pw - 30.0f, 5.0f, 24.0f,
                        24.0f, m.button_radius, 10.0f, 0u, p.popup_hover,
                        p.icon_dim, true, true);
    fHeaderSep.setColour(p.popup_separator);
    fHeaderSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 1.0f,
                      .y = header_h,
                      .width = pw - 2.0f,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});
    return fSurface.sync_frame(eng, state.active_ext_popup_uuid, 2.0f,
                               header_h + 1.0f, pw - 4.0f,
                               std::max(120.0f, ph - header_h - 3.0f), true);
  }

  void forEachChild(auto &&f) {
    f(fTitle);
    f(fCloseBtn);
    f(fHeaderSep);
    f(fSurface);
  }
};

struct addon_card : scene::Node {
  bordered_box fIconTile{};
  ext_bitmap_view fIconImg{};
  nodes::Text fIconMono{"", 14.0f, 0u, true};
  nodes::Text fName{"", 14.5f, 0u, true};
  nodes::Box<> fMvPill{0u};
  nodes::Text fMvText{"", 10.5f, 0u, true};
  nodes::Text fDesc{"", 12.0f, 0u, false};
  nodes::Text fMeta{"", 11.5f, 0u, false};
  text_pill_button fToggleBtn{};
  text_pill_button fPopupBtn{};
  text_pill_button fOptionsBtn{};
  text_pill_button fRemoveBtn{};

  addon_card() {
    fName.setElided(true);
    fDesc.setElided(true);
    fMeta.setElided(true);
  }

  void configure(requests *sink, const chrome_palette &p, bool dark,
                 const extension_entry &ext, skia::Sp<skia::SkImage> icon,
                 float x, float y, float width) {
    const float h = 114.0f;
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = width,
         .height = h,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = 8.0f,
         .background = p.viewport_card_bg,
         .border = scene::Border{.colour = ext.enabled ? p.viewport_card_border
                                                       : p.chrome_separator,
                                 .width = 1.0f},
         .visible = true});

    const colour badge_col = parse_hex_colour(ext.badge_color, p.accent);
    const bool has_icon = (icon != nullptr);
    fIconTile.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 14.0f,
                     .y = 16.0f,
                     .width = 38.0f,
                     .height = 38.0f,
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = 8.0f,
                     .background = ext.enabled ? p.button_checked_bg
                                               : ff_btn_bg(dark),
                     .border = scene::Border{.colour = ext.enabled
                                                           ? badge_col
                                                           : p.chrome_separator,
                                             .width = 1.0f},
                     .visible = !has_icon});
    fIconImg.configure(std::move(icon), scene::anchor::kTopLeft,
                       scene::anchor::kTopLeft, 17.0f, 19.0f, 32.0f, has_icon);
    fIconMono.setText(ext_monogram(ext.name));
    fIconMono.setColour(ext.enabled ? p.text : p.text_muted);
    fIconMono.apply({.anchor = scene::anchor::kTopLeft,
                     .origin = scene::anchor::kCentre,
                     .x = 33.0f,
                     .y = 35.0f,
                     .visible = !has_icon});

    const std::string title =
        ext.name + "  v" + (ext.version.empty() ? "1.0" : ext.version);
    fName.setText(title);
    fName.setColour(ext.enabled ? p.text : p.text_muted);
    fName.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 64.0f,
                 .y = 14.0f,
                 .maxWidth = std::max(100.0f, width - 250.0f),
                 .visible = true});

    const std::string mv_s = ext.manifest_version == 3 ? "MV3" : "MV2";
    fMvPill.setColour(ext.enabled ? p.button_checked_bg : ff_btn_bg(dark));
    fMvPill.apply({.anchor = scene::anchor::kTopRight,
                   .origin = scene::anchor::kTopRight,
                   .x = -120.0f,
                   .y = 14.0f,
                   .width = 38.0f,
                   .height = 20.0f,
                   .relativeSize = scene::axes::kNone,
                   .cornerRadius = 4.0f,
                   .visible = true});
    fMvText.setText(mv_s);
    fMvText.setColour(p.accent);
    fMvText.apply({.anchor = scene::anchor::kTopRight,
                   .origin = scene::anchor::kTopRight,
                   .x = -126.0f,
                   .y = 17.0f,
                   .visible = true});

    fToggleBtn.configure(
        sink, toggle_extension_enabled{ext.uuid, !ext.enabled},
        ext.enabled ? "Enabled" : "Disabled", 12.0f, width - 104.0f, 12.0f,
        90.0f, 26.0f, 4.0f,
        ext.enabled ? p.button_checked_bg : ff_btn_bg(dark), ff_btn_hover(dark),
        ext.enabled ? p.accent : p.text_muted,
        scene::Border{.colour = ext.enabled ? p.accent : ff_input_border(dark),
                      .width = 1.0f},
        true);

    fDesc.setText(ext.description.empty()
                      ? ("Gecko ID: " + ext.gecko_id)
                      : ext.description);
    fDesc.setColour(p.text_dim);
    fDesc.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 64.0f,
                 .y = 37.0f,
                 .maxWidth = std::max(120.0f, width - 80.0f),
                 .visible = true});

    std::string meta = "ID: " + ext.gecko_id + "  |  ";
    meta += ext.bg_running ? "BG: Active" : "BG: Idle";
    meta += "  |  CS: " + std::to_string(ext.content_script_count);
    if (ext.dynamic_cs_count > 0)
      meta += "+" + std::to_string(ext.dynamic_cs_count);
    meta += "  |  WR: " + std::to_string(ext.webrequest_hook_count);
    meta += "  |  DNR: " + std::to_string(ext.dnr_rule_count);
    if (ext.menu_count > 0)
      meta += "  |  Menus: " + std::to_string(ext.menu_count);
    if (ext.filter_count > 0)
      meta += "  |  Filtered: " + std::to_string(ext.filter_count);
    if (ext.blocked_count > 0)
      meta += "  |  Blocked: " + std::to_string(ext.blocked_count);
    fMeta.setText(std::move(meta));
    fMeta.setColour(p.text_muted);
    fMeta.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 64.0f,
                 .y = 57.0f,
                 .maxWidth = std::max(120.0f, width - 80.0f),
                 .visible = true});

    float bx = 64.0f;
    const float by = 78.0f;
    if (!ext.popup_url.empty() && ext.enabled) {
      fPopupBtn.configure(sink, activate_extension_action{ext.uuid},
                          "Open Popup", 12.0f, bx, by, 96.0f, 26.0f, 4.0f,
                          ff_btn_bg(dark), ff_btn_hover(dark), p.text,
                          scene::Border{.colour = ff_input_border(dark),
                                        .width = 1.0f},
                          true);
      bx += 104.0f;
    } else {
      fPopupBtn.apply({.visible = false});
    }
    if (!ext.options_url.empty() && ext.enabled) {
      fOptionsBtn.configure(sink, open_extension_options{ext.uuid}, "Options",
                            12.0f, bx, by, 76.0f, 26.0f, 4.0f, ff_btn_bg(dark),
                            ff_btn_hover(dark), p.text,
                            scene::Border{.colour = ff_input_border(dark),
                                          .width = 1.0f},
                            true);
      bx += 84.0f;
    } else {
      fOptionsBtn.apply({.visible = false});
    }
    fRemoveBtn.configure(sink, remove_extension{ext.uuid}, "Remove", 12.0f,
                         width - 96.0f, by, 82.0f, 26.0f, 4.0f, ff_btn_bg(dark),
                         ff_btn_hover(dark), p.text_dim,
                         scene::Border{.colour = ff_input_border(dark),
                                       .width = 1.0f},
                         true);
  }

  void hide() { this->apply({.visible = false}); }

  void forEachChild(auto &&f) {
    f(fIconTile);
    f(fIconImg);
    f(fIconMono);
    f(fName);
    f(fMvPill);
    f(fMvText);
    f(fDesc);
    f(fMeta);
    f(fToggleBtn);
    f(fPopupBtn);
    f(fOptionsBtn);
    f(fRemoveBtn);
  }
};

struct about_nav_rail : scene::Node {
  scroll_controller fScroll{};
  ff_category_item fNavGeneral{};
  ff_category_item fNavHome{};
  ff_category_item fNavSearch{};
  ff_category_item fNavPrivacy{};
  nodes::Box<> fNavDivider{0u};
  ff_category_item fNavContainers{};
  ff_category_item fNavAddons{};
  ff_category_item fNavConfig{};
  nodes::Box<> fThumb{0u};

  about_nav_rail() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const chrome_palette &p,
                 std::string_view active_section, bool is_config,
                 bool is_addons, bool searching, float x, float y, float width,
                 float height, bool visible) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = p.viewport_bg,
                 .visible = visible});
    if (!visible) {
      fScroll.reset();
      return;
    }

    const float item_w = std::max(60.0f, width - 24.0f);
    const float bottom_links_y = std::max(264.0f, height - 164.0f);
    const float content_h = bottom_links_y + 154.0f;
    if (fScroll.update_extents(height, content_h))
      this->markDamaged();
    const float sy = -fScroll.offset;

    const bool sel_gen =
        !is_config && !is_addons && !searching && active_section == "general";
    const bool sel_home =
        !is_config && !is_addons && !searching && active_section == "home";
    const bool sel_search =
        !is_config && !is_addons && !searching && active_section == "search";
    const bool sel_priv =
        !is_config && !is_addons && !searching && active_section == "privacy";
    const bool sel_cont =
        !is_config && !is_addons && !searching && active_section == "containers";

    fNavGeneral.configure(sink, p, icons::settings(), "General", sel_gen,
                          set_prefs_section{"general"}, 12.0f, 34.0f + sy,
                          item_w, 44.0f);
    fNavHome.configure(sink, p, icons::home(), "Home", sel_home,
                       set_prefs_section{"home"}, 12.0f, 80.0f + sy, item_w,
                       44.0f);
    fNavSearch.configure(sink, p, icons::search_glass(), "Search", sel_search,
                         set_prefs_section{"search"}, 12.0f, 126.0f + sy,
                         item_w, 44.0f);
    fNavPrivacy.configure(sink, p, icons::lock(), "Privacy & Security",
                          sel_priv, set_prefs_section{"privacy"}, 12.0f,
                          172.0f + sy, item_w, 44.0f);

    fNavDivider.setColour(p.chrome_separator);
    fNavDivider.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 16.0f,
                       .y = bottom_links_y - 12.0f + sy,
                       .width = std::max(40.0f, width - 32.0f),
                       .height = 1.0f,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});

    fNavContainers.configure(sink, p, icons::tabs_icon(), "Containers",
                             sel_cont, set_prefs_section{"containers"}, 12.0f,
                             bottom_links_y + sy, item_w, 42.0f);
    fNavAddons.configure(sink, p, icons::extension(), "Extensions & Themes",
                         is_addons, open_addons{}, 12.0f,
                         bottom_links_y + 46.0f + sy, item_w, 42.0f);
    fNavConfig.configure(sink, p, icons::shield(), "about:config", is_config,
                         open_about_config{}, 12.0f,
                         bottom_links_y + 92.0f + sy, item_w, 42.0f);
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    f(fNavGeneral);
    f(fNavHome);
    f(fNavSearch);
    f(fNavPrivacy);
    f(fNavDivider);
    f(fNavContainers);
    f(fNavAddons);
    f(fNavConfig);
    f(fThumb);
  }
};

// Scrollable 1:1 classic Firefox about:preferences, about:config, and about:newtab body.
struct about_scroll_body : scene::Node {
  scroll_controller fScroll{};
  bool fSmoothScroll = true;
  std::string fLastPageKey;

  // Common category heading.
  nodes::Text fHeading{"", 22.0f, 0u, false};
  nodes::Text fSubheading{"", 12.5f, 0u, false};
  std::array<nodes::Box<>, 14> fDividers{
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}};

  // ---- about:newtab (Firefox Home) ----
  nodes::Text fNewtabTitle{"Progressive Browser", 30.0f, 0u, true};
  nodes::Text fNewtabSub{"", 13.0f, 0u, false};
  bordered_box fNewtabSearchBox{};
  nodes::Icon fNewtabSearchIcon{icons::search_glass(), 0u};
  std::shared_ptr<text_sink> fNewtabSink = std::make_shared<text_sink>();
  widgets::TextArea<url_submit> fNewtabSearchInput{
      widgets::Theme{}, "Search the web or enter address (or @wiki, @ddg)",
      url_submit{fNewtabSink}};
  nodes::Text fNewtabShortcutsLabel{"Shortcuts", 13.5f, 0u, true};
  std::array<shortcut_tile, 8> fShortcuts{};
  nodes::Text fNewtabRecentLabel{"Recent Activity", 13.5f, 0u, true};
  std::array<recent_activity_card, 4> fRecentCards{};
  text_pill_button fNewtabMetaBtn{};

  // ---- Find in Settings cross-category search results ----
  nodes::Text fSearchResultsSummary{"", 12.5f, 0u, false};
  std::array<ff_search_result_row, 24> fSearchResultRows{};

  // ---- GENERAL: Startup & Tabs ----
  nodes::Text fGenStartupTitle{"Startup", 16.0f, 0u, true};
  ff_checkbox_row fOptRestoreSession{};

  nodes::Text fGenTabsTitle{"Tabs", 16.0f, 0u, true};
  ff_checkbox_row fOptOpenLinksInTabs{};
  ff_checkbox_row fOptSwitchToNewTabs{};
  ff_checkbox_row fOptConfirmCloseTabs{};
  ff_checkbox_row fOptEnableContainers{};
  text_pill_button fContainerSettingsBtn{};

  // ---- GENERAL: Browser Layout ----
  nodes::Text fGenLayoutTitle{"Browser Layout", 16.0f, 0u, true};
  ff_radio_row fRadHorizTabs{};
  ff_radio_row fRadVertTabs{};
  ff_checkbox_row fOptShowBookmarksBar{};
  nodes::Text fEraSubLabel{"Firefox UI Era & Toolbar Density", 13.0f, 0u, true};
  text_pill_button fEraProton{};
  text_pill_button fEraNova{};
  text_pill_button fEraPhoton{};
  text_pill_button fEraAustralis{};
  text_pill_button fDensityCompact{};
  text_pill_button fDensityNormal{};
  text_pill_button fDensityTouch{};

  // ---- GENERAL: Language and Appearance ----
  nodes::Text fGenAppearTitle{"Language and Appearance", 16.0f, 0u, true};
  nodes::Text fAppearThemeSub{"Website appearance", 13.5f, 0u, true};
  ff_radio_row fRadThemeDark{};
  ff_radio_row fRadThemeLight{};
  nodes::Text fFontsSub{"Fonts", 13.5f, 0u, true};
  nodes::Text fFontFamilyLbl{"Default font", 13.0f, 0u, false};
  ff_dropdown_btn fFontFamilyDrop{};
  nodes::Text fFontSizeLbl{"Size", 13.0f, 0u, false};
  ff_dropdown_btn fFontSizeDrop{};
  text_pill_button fFontsAdvancedBtn{};
  nodes::Text fZoomSub{"Zoom", 13.5f, 0u, true};
  nodes::Text fZoomLbl{"Default zoom", 13.0f, 0u, false};
  text_pill_button fZoomOutBtn{};
  text_pill_button fZoomValBtn{};
  text_pill_button fZoomInBtn{};
  ff_checkbox_row fOptZoomTextOnly{};
  nodes::Text fLangSub{"Language", 13.5f, 0u, true};
  nodes::Text fLangLbl{"Choose your preferred language for displaying pages", 13.0f, 0u, false};
  nodes::Text fLangCurrentVal{"", 12.0f, 0u, false};
  text_pill_button fLangChooseBtn{};
  ff_checkbox_row fOptSpellcheck{};

  // ---- GENERAL: Files and Applications (Downloads) ----
  nodes::Text fGenFilesTitle{"Files and Applications", 16.0f, 0u, true};
  nodes::Text fDownloadsSub{"Downloads", 13.5f, 0u, true};
  ff_radio_row fRadDlSaveTo{};
  bordered_box fDownloadsInputBox{};
  std::shared_ptr<text_sink> fDownloadsSink = std::make_shared<text_sink>();
  widgets::TextArea<downloads_dir_submit> fDownloadsDirInput{
      widgets::Theme{}, "~/Downloads (press Enter)",
      downloads_dir_submit{fDownloadsSink}};
  std::string fSyncedDownloadsDir;
  text_pill_button fDlPresetDownloads{};
  text_pill_button fDlPresetDesktop{};
  text_pill_button fDlPresetTmp{};
  ff_radio_row fRadDlAlwaysAsk{};

  // ---- GENERAL: Performance ----
  nodes::Text fGenPerfTitle{"Performance", 16.0f, 0u, true};
  ff_checkbox_row fOptRecPerf{};
  ff_checkbox_row fOptHwAccel{};

  // ---- GENERAL: Browsing ----
  nodes::Text fGenBrowsingTitle{"Browsing", 16.0f, 0u, true};
  ff_checkbox_row fOptAutoscroll{};
  ff_checkbox_row fOptSmoothScroll{};
  ff_checkbox_row fOptCaretBrowsing{};
  ff_checkbox_row fOptFindAsYouType{};

  // ---- GENERAL: Network Settings (opens Firefox Connection Settings SubDialog) ----
  nodes::Text fGenNetworkTitle{"Network Settings", 16.0f, 0u, true};
  nodes::Text fNetSettingsDesc{"Configure how Progressive Browser connects to the internet.", 13.0f, 0u, false};
  nodes::Text fNetSettingsStatus{"", 12.0f, 0u, false};
  text_pill_button fNetSettingsBtn{};

  // ---- HOME section ----
  nodes::Text fHomeWindowsTitle{"New Windows and Tabs", 16.0f, 0u, true};
  nodes::Text fHomepageLbl{"Homepage and new windows", 13.0f, 0u, false};
  bordered_box fHomepageInputBox{};
  std::shared_ptr<text_sink> fHomepageSink = std::make_shared<text_sink>();
  widgets::TextArea<homepage_submit> fHomepageInput{
      widgets::Theme{}, "about:newtab or custom URL (press Enter)",
      homepage_submit{fHomepageSink}};
  std::string fSyncedHomepage;
  text_pill_button fHomeUseCurrentBtn{};
  text_pill_button fHomePresetNewtab{};
  text_pill_button fHomePresetBlank{};
  text_pill_button fHomeRestoreBtn{};
  nodes::Text fNewtabsLbl{"New tabs", 13.0f, 0u, false};
  ff_dropdown_btn fNewtabsDrop{};

  nodes::Text fHomeContentTitle{"Firefox Home Content", 16.0f, 0u, true};
  ff_checkbox_row fOptHomeSearch{};
  ff_checkbox_row fOptHomeShortcuts{};
  ff_checkbox_row fOptHomeRecent{};
  text_pill_button fOpenNewtabPreviewBtn{};

  // ---- SEARCH section ----
  nodes::Text fSearchBarTitle{"Search Bar", 16.0f, 0u, true};
  ff_radio_row fRadSearchUnified{};
  ff_radio_row fRadSearchSeparate{};
  nodes::Text fSearchEngineTitle{"Default Search Engine", 16.0f, 0u, true};
  nodes::Text fSearchEngineSub{"This is your default search engine in the address bar and search bar.", 12.5f, 0u, false};
  ff_dropdown_btn fSearchEngineDrop{};
  nodes::Text fSearchSuggestTitle{"Search Suggestions", 16.0f, 0u, true};
  ff_checkbox_row fOptSearchSuggestions{};
  nodes::Text fAddressBarSuggestTitle{"Address Bar — Firefox Suggest", 16.0f, 0u, true};
  nodes::Text fAddressBarSuggestSub{"When using the address bar, suggest:", 12.5f, 0u, false};
  ff_checkbox_row fOptSuggestHistory{};
  ff_checkbox_row fOptSuggestBookmarks{};
  ff_checkbox_row fOptSuggestTabs{};
  nodes::Text fSearchShortcutsTitle{"Search Shortcuts", 16.0f, 0u, true};
  nodes::Text fSearchShortcutsSub{"Type a keyword like @wiki or @ddg followed by your query in the address bar.", 12.5f, 0u, false};
  std::array<ff_shortcut_row, 6> fShortcutRows{};

  // ---- PRIVACY & SECURITY section ----
  nodes::Text fPrivEtpTitle{"Browser Privacy — Enhanced Tracking Protection", 16.0f, 0u, true};
  nodes::Text fPrivEtpSub{"Trackers follow you around online to collect information about your browsing habits and interests.", 12.5f, 0u, false};
  ff_etp_card fEtpStandardCard{};
  ff_etp_card fEtpStrictCard{};
  ff_etp_card fEtpCustomCard{};
  ff_checkbox_row fOptCustomTrackers{};
  ff_checkbox_row fOptCustom3pCookies{};
  ff_checkbox_row fOptCustomPings{};
  ff_checkbox_row fOptCustomWebrtc{};

  nodes::Text fPrivWebTitle{"Website Privacy Preferences", 16.0f, 0u, true};
  ff_checkbox_row fOptSendGpc{};
  ff_checkbox_row fOptSendDnt{};
  nodes::Text fRefererSub{"Cross-site Referer policy", 13.0f, 0u, true};
  ff_radio_row fRadRefDefault{};
  ff_radio_row fRadRefOrigin{};
  ff_radio_row fRadRefStrip{};

  nodes::Text fPrivCookiesTitle{"Cookies and Site Data", 16.0f, 0u, true};
  nodes::Text fProfilePathText{"", 12.5f, 0u, false};
  nodes::Text fProfileStatsText{"", 12.0f, 0u, false};
  nodes::Text fPrivacyFeedbackText{"", 12.5f, 0u, true};
  text_pill_button fClearAllBtn{};
  text_pill_button fClearCookiesBtn{};
  text_pill_button fSaveNowBtn{};
  ff_checkbox_row fOptClearCookiesOnClose{};

  // Passwords & Local Primary Password Vault (Zero OS Keyring — Firefox parity)
  nodes::Text fPrivPassTitle{"Passwords", 16.0f, 0u, true};
  nodes::Text fPrivPassSub{
      "Secrets and profile keys stay inside your profile folder — never sent to KWallet, GNOME Keyring, or XDG Secret Portal.",
      12.5f, 0u, false};
  bordered_box fVaultStatusCard{};
  nodes::Text fVaultStatusText{"", 12.5f, 0u, true};
  ff_checkbox_row fOptPrimaryPassword{};
  text_pill_button fChangePrimaryPwBtn{};
  text_pill_button fVaultLockToggleBtn{};

  nodes::Text fPrivHistoryTitle{"History", 16.0f, 0u, true};
  nodes::Text fHistoryModeLbl{"Progressive Browser will", 13.0f, 0u, false};
  ff_dropdown_btn fHistoryModeDrop{};
  ff_checkbox_row fOptSaveHistory{};
  ff_checkbox_row fOptClearHistOnClose{};
  ff_checkbox_row fOptEphemeralCache{};
  text_pill_button fClearHistBtn{};

  nodes::Text fPrivPermTitle{"Permissions", 16.0f, 0u, true};
  std::array<ff_perm_row, 7> fPermRows{};
  ff_checkbox_row fOptBlockPopups{};
  ff_checkbox_row fOptJavascript{};

  nodes::Text fPrivHttpsTitle{"Security — HTTPS-Only Mode", 16.0f, 0u, true};
  nodes::Text fPrivHttpsSub{"HTTPS provides a secure, encrypted connection between Progressive Browser and the websites you visit.", 12.5f, 0u, false};
  ff_radio_row fRadHttpsAll{};
  ff_radio_row fRadHttpsOff{};

  // Cromite / RFP Anti-Fingerprinting Hardening
  nodes::Text fPrivFpTitle{"Fingerprinting Protection (Cromite / RFP)", 16.0f, 0u, true};
  nodes::Text fPrivFpSub{
      "Engine-level anti-fingerprinting patches (Canvas/WebGL/Audio noise, hardware caps, UTC timezone) applied to Chromium.",
      12.5f, 0u, false};
  ff_checkbox_row fOptFpRfp{};
  ff_checkbox_row fOptFpCanvas{};
  ff_checkbox_row fOptFpWebgl{};
  ff_checkbox_row fOptFpAudio{};
  ff_checkbox_row fOptFpHardware{};
  ff_checkbox_row fOptFpTimezone{};

  // Certificates — Profile-Local NSS Isolation
  nodes::Text fPrivCertTitle{"Certificates", 16.0f, 0u, true};
  nodes::Text fPrivCertSub{
      "Keep TLS trust databases self-contained per profile instead of sharing the host ~/.pki/nssdb.",
      12.5f, 0u, false};
  ff_checkbox_row fOptIsolateNss{};
  text_pill_button fViewCertsBtn{};

  nodes::Text fPrivDohTitle{"DNS over HTTPS", 16.0f, 0u, true};
  nodes::Text fPrivDohSub{"Domain Name System (DNS) over HTTPS sends your request for a domain name through an encrypted connection.", 12.5f, 0u, false};
  bordered_box fDohStatusCard{};
  nodes::Text fDohStatusText{"", 12.5f, 0u, true};
  ff_radio_row fRadDohDefault{};
  ff_radio_row fRadDohIncreased{};
  ff_radio_row fRadDohMax{};
  ff_radio_row fRadDohOff{};
  nodes::Text fDohProvLbl{"Choose provider:", 13.0f, 0u, false};
  ff_dropdown_btn fDohProviderDrop{};

  // ---- CONTAINERS section ----
  text_pill_button fBackToGeneralBtn{};
  nodes::Text fContainersInfoText{"", 12.5f, 0u, false};
  std::array<container_manage_card, 4> fContainerCards{};

  // ---- about:config section (typed live preferences) ----
  bordered_box fConfigSearchBox{};
  nodes::Icon fConfigSearchIcon{icons::search_glass(), 0u};
  widgets::TextArea<noop_submit> fConfigSearchInput{
      widgets::Theme{}, "Search preference name (e.g. privacy, network, permissions)",
      noop_submit{}};
  nodes::Text fConfigCountText{"", 12.0f, 0u, false};
  std::array<config_pref_row, 137> fConfigRows{};

  // ---- about:privacy (FOSS Privacy & Anti-Fingerprinting Dashboard) ----
  nodes::Text fPrivDashTitle{"Privacy & Anti-Fingerprinting Dashboard", 20.0f, 0u, true};
  nodes::Text fPrivDashSub{
      "100% clean-room AGPL-3.0-only shell, icons & tokens — 106/106 Chromium privacy critiques mitigated.",
      12.5f, 0u, false};
  bordered_box fPrivDashStatsCard{};
  nodes::Text fPrivDashStats1{"", 13.0f, 0u, true};
  nodes::Text fPrivDashStats2{"", 12.0f, 0u, false};
  nodes::Text fPrivDashLibreJs{"", 12.0f, 0u, false};
  nodes::Text fPrivDashAudit{"", 12.5f, 0u, true};
  nodes::Text fPrivDashAuditHint{"", 11.5f, 0u, false};
  nodes::Text fPrivDashPresetLbl{"Hardening Profile Preset", 14.5f, 0u, true};
  text_pill_button fPrivPresetStd{};
  text_pill_button fPrivPresetStrict{};
  text_pill_button fPrivPresetMax{};
  text_pill_button fPrivPresetZeroJs{};
  nodes::Text fPrivDashToolsLbl{"Session, Tor & Declarative Policy Controls", 14.5f, 0u, true};
  text_pill_button fPrivLibreJsBtn{};
  text_pill_button fPrivNewIdBtn{};
  text_pill_button fPrivExportBtn{};
  text_pill_button fPrivImportBtn{};
  text_pill_button fPrivTorBtn{};
  text_pill_button fPrivExpBmBtn{};
  text_pill_button fPrivImpBmBtn{};
  text_pill_button fPrivExpBackupBtn{};
  text_pill_button fPrivImpBackupBtn{};
  nodes::Text fPrivFiltersLbl{"Native ABP / uBlock Origin / Hosts Filter Lists", 14.5f, 0u, true};
  nodes::Text fPrivFiltersInfo{"", 12.0f, 0u, false};
  text_pill_button fPrivReloadFiltersBtn{};
  nodes::Text fPrivLogLbl{"Live Privacy Shield Log (Recent Blocked Requests)", 14.5f, 0u, true};
  text_pill_button fPrivLogClearBtn{};
  bordered_box fPrivLogCard{};
  std::array<nodes::Text, 8> fPrivLogRows{
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
  };
  nodes::Text fPrivDashFeedback{"", 12.0f, 0u, true};

  // ---- about:certificate (Live TLS Certificate & Connection Inspector) ----
  nodes::Text fCertViewTitle{"TLS Certificate & Security Inspector", 20.0f, 0u, true};
  nodes::Text fCertViewSub{"", 12.5f, 0u, false};
  bordered_box fCertViewCard{};
  nodes::Text fCertProtoLine{"", 13.0f, 0u, true};
  nodes::Text fCertCipherLine{"", 12.5f, 0u, false};
  nodes::Text fCertSubjectLine{"", 12.0f, 0u, false};
  nodes::Text fCertIssuerLine{"", 12.0f, 0u, false};
  nodes::Text fCertFpLine{"", 11.5f, 0u, false};
  nodes::Text fCertNetLine{"", 12.0f, 0u, false};
  text_pill_button fCertPrivBtn{};

  // ---- about:addons (Firefox Add-ons Manager & PB-GeckoExt) ----
  bordered_box fAddonInstallCard{};
  nodes::Text fAddonInstallTitle{"Install Firefox Extension (.xpi or unpacked folder)", 14.5f, 0u, true};
  bordered_box fAddonPathBox{};
  widgets::TextArea<noop_submit> fAddonPathInput{
      widgets::Theme{}, "/path/to/extension.xpi or unpacked Firefox add-on folder",
      noop_submit{}};
  callback_pill_button fAddonInstallBtn{};
  nodes::Text fAddonStatusText{"", 12.0f, 0u, true};
  nodes::Text fAddonListTitle{"Installed Extensions", 16.0f, 0u, true};
  bordered_box fAddonEmptyCard{};
  nodes::Text fAddonEmptyTitle{"No Firefox extensions installed yet", 14.0f, 0u, true};
  nodes::Text fAddonEmptyHint{
      "Install any Firefox .xpi package or unpacked folder above, or launch with --install-extension=/path/to/addon.xpi.",
      12.0f, 0u, false};
  std::array<addon_card, 16> fAddonCards{};
  bordered_box fAddonCompatCard{};
  nodes::Text fAddonCompatTitle{"PB-GeckoExt — Firefox WebExtension Translation Layer (MV2 + MV3)", 13.5f, 0u, true};
  nodes::Text fAddonCompatBody1{
      "Active: moz-extension://, V8 BG hosts (MV2/MV3/importScripts), static+dynamic CS, blocking webRequest + Gecko filterResponseData, DNR, PNG icons.",
      11.5f, 0u, false};
  nodes::Text fAddonCompatBody2{
      "Translated browser.* / chrome.* APIs: runtime+Port, storage, tabs, scripting, contentScripts, cookies (per-container), native menus, bookmarks, history, privacy.",
      11.5f, 0u, false};

  nodes::Box<> fThumb{0u};

  about_scroll_body() {
    this->fState.fMasking = true;
    fNewtabSearchInput.setSingleLine(true);
    fDownloadsDirInput.setSingleLine(true);
    fHomepageInput.setSingleLine(true);
    fConfigSearchInput.setSingleLine(true);
    fAddonPathInput.setSingleLine(true);
    fAddonStatusText.setElided(true);
    fAddonEmptyHint.setElided(true);
    fAddonCompatBody1.setElided(true);
    fAddonCompatBody2.setElided(true);
    fProfilePathText.setElided(true);
    fProfileStatsText.setElided(true);
    fPrivacyFeedbackText.setElided(true);
    fContainersInfoText.setElided(true);
    fSubheading.setElided(true);
    fPrivEtpSub.setElided(true);
    fPrivPassSub.setElided(true);
    fVaultStatusText.setElided(true);
    fPrivFpSub.setElided(true);
    fPrivCertSub.setElided(true);
    fPrivHttpsSub.setElided(true);
    fPrivDohSub.setElided(true);
    fNetSettingsDesc.setElided(true);
    fNetSettingsStatus.setElided(true);
    fLangCurrentVal.setElided(true);
    fSearchEngineSub.setElided(true);
    fSearchShortcutsSub.setElided(true);
    for (auto &lr : fPrivLogRows)
      lr.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, fSmoothScroll ? 48.0f : 88.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, fSmoothScroll ? 48.0f : 88.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void hide_all_sections() {
    fHeading.apply({.visible = false});
    fSubheading.apply({.visible = false});
    for (auto &d : fDividers)
      d.apply({.visible = false});

    fNewtabTitle.apply({.visible = false});
    fNewtabSub.apply({.visible = false});
    fNewtabSearchBox.apply({.visible = false});
    fNewtabSearchIcon.apply({.visible = false});
    fNewtabSearchInput.apply({.visible = false});
    fNewtabShortcutsLabel.apply({.visible = false});
    for (auto &sc : fShortcuts) sc.hide();
    fNewtabRecentLabel.apply({.visible = false});
    for (auto &rc : fRecentCards) rc.hide();
    fNewtabMetaBtn.apply({.visible = false});

    fSearchResultsSummary.apply({.visible = false});
    for (auto &r : fSearchResultRows) r.hide();

    fGenStartupTitle.apply({.visible = false});
    fOptRestoreSession.hide();
    fGenTabsTitle.apply({.visible = false});
    fOptOpenLinksInTabs.hide();
    fOptSwitchToNewTabs.hide();
    fOptConfirmCloseTabs.hide();
    fOptEnableContainers.hide();
    fContainerSettingsBtn.apply({.visible = false});

    fGenLayoutTitle.apply({.visible = false});
    fRadHorizTabs.hide();
    fRadVertTabs.hide();
    fOptShowBookmarksBar.hide();
    fEraSubLabel.apply({.visible = false});
    fEraProton.apply({.visible = false});
    fEraNova.apply({.visible = false});
    fEraPhoton.apply({.visible = false});
    fEraAustralis.apply({.visible = false});
    fDensityCompact.apply({.visible = false});
    fDensityNormal.apply({.visible = false});
    fDensityTouch.apply({.visible = false});

    fGenAppearTitle.apply({.visible = false});
    fAppearThemeSub.apply({.visible = false});
    fRadThemeDark.hide();
    fRadThemeLight.hide();
    fFontsSub.apply({.visible = false});
    fFontFamilyLbl.apply({.visible = false});
    fFontFamilyDrop.hide();
    fFontSizeLbl.apply({.visible = false});
    fFontSizeDrop.hide();
    fFontsAdvancedBtn.apply({.visible = false});
    fZoomSub.apply({.visible = false});
    fZoomLbl.apply({.visible = false});
    fZoomOutBtn.apply({.visible = false});
    fZoomValBtn.apply({.visible = false});
    fZoomInBtn.apply({.visible = false});
    fOptZoomTextOnly.hide();
    fLangSub.apply({.visible = false});
    fLangLbl.apply({.visible = false});
    fLangCurrentVal.apply({.visible = false});
    fLangChooseBtn.apply({.visible = false});
    fOptSpellcheck.hide();

    fGenFilesTitle.apply({.visible = false});
    fDownloadsSub.apply({.visible = false});
    fRadDlSaveTo.hide();
    fDownloadsInputBox.apply({.visible = false});
    fDownloadsDirInput.apply({.visible = false});
    fDlPresetDownloads.apply({.visible = false});
    fDlPresetDesktop.apply({.visible = false});
    fDlPresetTmp.apply({.visible = false});
    fRadDlAlwaysAsk.hide();

    fGenPerfTitle.apply({.visible = false});
    fOptRecPerf.hide();
    fOptHwAccel.hide();

    fGenBrowsingTitle.apply({.visible = false});
    fOptAutoscroll.hide();
    fOptSmoothScroll.hide();
    fOptCaretBrowsing.hide();
    fOptFindAsYouType.hide();

    fGenNetworkTitle.apply({.visible = false});
    fNetSettingsDesc.apply({.visible = false});
    fNetSettingsStatus.apply({.visible = false});
    fNetSettingsBtn.apply({.visible = false});

    fHomeWindowsTitle.apply({.visible = false});
    fHomepageLbl.apply({.visible = false});
    fHomepageInputBox.apply({.visible = false});
    fHomepageInput.apply({.visible = false});
    fHomeUseCurrentBtn.apply({.visible = false});
    fHomePresetNewtab.apply({.visible = false});
    fHomePresetBlank.apply({.visible = false});
    fHomeRestoreBtn.apply({.visible = false});
    fNewtabsLbl.apply({.visible = false});
    fNewtabsDrop.hide();
    fHomeContentTitle.apply({.visible = false});
    fOptHomeSearch.hide();
    fOptHomeShortcuts.hide();
    fOptHomeRecent.hide();
    fOpenNewtabPreviewBtn.apply({.visible = false});

    fSearchBarTitle.apply({.visible = false});
    fRadSearchUnified.hide();
    fRadSearchSeparate.hide();
    fSearchEngineTitle.apply({.visible = false});
    fSearchEngineSub.apply({.visible = false});
    fSearchEngineDrop.hide();
    fSearchSuggestTitle.apply({.visible = false});
    fOptSearchSuggestions.hide();
    fAddressBarSuggestTitle.apply({.visible = false});
    fAddressBarSuggestSub.apply({.visible = false});
    fOptSuggestHistory.hide();
    fOptSuggestBookmarks.hide();
    fOptSuggestTabs.hide();
    fSearchShortcutsTitle.apply({.visible = false});
    fSearchShortcutsSub.apply({.visible = false});
    for (auto &r : fShortcutRows) r.hide();

    fPrivEtpTitle.apply({.visible = false});
    fPrivEtpSub.apply({.visible = false});
    fEtpStandardCard.hide();
    fEtpStrictCard.hide();
    fEtpCustomCard.hide();
    fOptCustomTrackers.hide();
    fOptCustom3pCookies.hide();
    fOptCustomPings.hide();
    fOptCustomWebrtc.hide();
    fPrivWebTitle.apply({.visible = false});
    fOptSendGpc.hide();
    fOptSendDnt.hide();
    fRefererSub.apply({.visible = false});
    fRadRefDefault.hide();
    fRadRefOrigin.hide();
    fRadRefStrip.hide();
    fPrivCookiesTitle.apply({.visible = false});
    fProfilePathText.apply({.visible = false});
    fProfileStatsText.apply({.visible = false});
    fPrivacyFeedbackText.apply({.visible = false});
    fClearAllBtn.apply({.visible = false});
    fClearCookiesBtn.apply({.visible = false});
    fSaveNowBtn.apply({.visible = false});
    fOptClearCookiesOnClose.hide();
    fPrivPassTitle.apply({.visible = false});
    fPrivPassSub.apply({.visible = false});
    fVaultStatusCard.apply({.visible = false});
    fVaultStatusText.apply({.visible = false});
    fOptPrimaryPassword.hide();
    fChangePrimaryPwBtn.apply({.visible = false});
    fVaultLockToggleBtn.apply({.visible = false});
    fPrivHistoryTitle.apply({.visible = false});
    fHistoryModeLbl.apply({.visible = false});
    fHistoryModeDrop.hide();
    fOptSaveHistory.hide();
    fOptClearHistOnClose.hide();
    fOptEphemeralCache.hide();
    fClearHistBtn.apply({.visible = false});
    fPrivPermTitle.apply({.visible = false});
    for (auto &pr : fPermRows) pr.hide();
    fOptBlockPopups.hide();
    fOptJavascript.hide();
    fPrivHttpsTitle.apply({.visible = false});
    fPrivHttpsSub.apply({.visible = false});
    fRadHttpsAll.hide();
    fRadHttpsOff.hide();
    fPrivFpTitle.apply({.visible = false});
    fPrivFpSub.apply({.visible = false});
    fOptFpRfp.hide();
    fOptFpCanvas.hide();
    fOptFpWebgl.hide();
    fOptFpAudio.hide();
    fOptFpHardware.hide();
    fOptFpTimezone.hide();
    fPrivCertTitle.apply({.visible = false});
    fPrivCertSub.apply({.visible = false});
    fOptIsolateNss.hide();
    fViewCertsBtn.apply({.visible = false});
    fPrivDohTitle.apply({.visible = false});
    fPrivDohSub.apply({.visible = false});
    fDohStatusCard.apply({.visible = false});
    fDohStatusText.apply({.visible = false});
    fRadDohDefault.hide();
    fRadDohIncreased.hide();
    fRadDohMax.hide();
    fRadDohOff.hide();
    fDohProvLbl.apply({.visible = false});
    fDohProviderDrop.hide();

    fBackToGeneralBtn.apply({.visible = false});
    fContainersInfoText.apply({.visible = false});
    for (auto &c : fContainerCards) c.hide();

    fConfigSearchBox.apply({.visible = false});
    fConfigSearchIcon.apply({.visible = false});
    fConfigSearchInput.apply({.visible = false});
    fConfigCountText.apply({.visible = false});
    for (auto &row : fConfigRows) row.hide();

    fPrivDashTitle.apply({.visible = false});
    fPrivDashSub.apply({.visible = false});
    fPrivDashStatsCard.apply({.visible = false});
    fPrivDashStats1.apply({.visible = false});
    fPrivDashStats2.apply({.visible = false});
    fPrivDashLibreJs.apply({.visible = false});
    fPrivDashAudit.apply({.visible = false});
    fPrivDashAuditHint.apply({.visible = false});
    fPrivDashPresetLbl.apply({.visible = false});
    fPrivPresetStd.apply({.visible = false});
    fPrivPresetStrict.apply({.visible = false});
    fPrivPresetMax.apply({.visible = false});
    fPrivPresetZeroJs.apply({.visible = false});
    fPrivDashToolsLbl.apply({.visible = false});
    fPrivLibreJsBtn.apply({.visible = false});
    fPrivNewIdBtn.apply({.visible = false});
    fPrivExportBtn.apply({.visible = false});
    fPrivImportBtn.apply({.visible = false});
    fPrivTorBtn.apply({.visible = false});
    fPrivExpBmBtn.apply({.visible = false});
    fPrivImpBmBtn.apply({.visible = false});
    fPrivExpBackupBtn.apply({.visible = false});
    fPrivImpBackupBtn.apply({.visible = false});
    fPrivFiltersLbl.apply({.visible = false});
    fPrivFiltersInfo.apply({.visible = false});
    fPrivReloadFiltersBtn.apply({.visible = false});
    fPrivLogLbl.apply({.visible = false});
    fPrivLogClearBtn.apply({.visible = false});
    fPrivLogCard.apply({.visible = false});
    for (auto &lr : fPrivLogRows)
      lr.apply({.visible = false});
    fPrivDashFeedback.apply({.visible = false});

    fCertViewTitle.apply({.visible = false});
    fCertViewSub.apply({.visible = false});
    fCertViewCard.apply({.visible = false});
    fCertProtoLine.apply({.visible = false});
    fCertCipherLine.apply({.visible = false});
    fCertSubjectLine.apply({.visible = false});
    fCertIssuerLine.apply({.visible = false});
    fCertFpLine.apply({.visible = false});
    fCertNetLine.apply({.visible = false});
    fCertPrivBtn.apply({.visible = false});

    fAddonInstallCard.apply({.visible = false});
    fAddonInstallTitle.apply({.visible = false});
    fAddonPathBox.apply({.visible = false});
    fAddonPathInput.apply({.visible = false});
    fAddonInstallBtn.apply({.visible = false});
    fAddonStatusText.apply({.visible = false});
    fAddonListTitle.apply({.visible = false});
    fAddonEmptyCard.apply({.visible = false});
    fAddonEmptyTitle.apply({.visible = false});
    fAddonEmptyHint.apply({.visible = false});
    for (auto &ac : fAddonCards) ac.hide();
    fAddonCompatCard.apply({.visible = false});
    fAddonCompatTitle.apply({.visible = false});
    fAddonCompatBody1.apply({.visible = false});
    fAddonCompatBody2.apply({.visible = false});
  }

  void configure(
      requests *sink, const browser_state &state, const chrome_palette &p,
      const chrome_metrics &m, std::string_view url,
      const std::string &find_query, float x, float y, float width,
      float height,
      const std::unordered_map<std::string, cached_favicon> *ext_icons =
          nullptr) {
    fNewtabSink->asked = sink;
    fDownloadsSink->asked = sink;
    fHomepageSink->asked = sink;
    fSmoothScroll = state.prefs.browsing_smooth_scroll;

    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = true});

    const bool is_newtab = (url == "about:newtab");
    const bool is_config = (url == "about:config");
    const bool is_addons = (url == "about:addons");
    const bool is_privacy_dash = (url == "about:privacy");
    const bool is_cert_view = (url == "about:certificate");
    const bool is_special_about =
        is_newtab || is_config || is_addons || is_privacy_dash || is_cert_view;
    const bool searching = !is_special_about && !find_query.empty();
    const std::string page_key =
        searching ? ("search:" + find_query)
                  : (std::string(url) + "#" + state.prefs_section);
    if (page_key != fLastPageKey) {
      fLastPageKey = page_key;
      fScroll.reset();
    }

    hide_all_sections();

    const bool dark = (state.scheme == color_scheme::dark);
    const std::string_view sec = state.prefs_section;
    const bool is_home = !is_special_about && !searching && sec == "home";
    const bool is_search = !is_special_about && !searching && sec == "search";
    const bool is_privacy = !is_special_about && !searching && sec == "privacy";
    const bool is_containers =
        !is_special_about && !searching && sec == "containers";
    const bool is_general = !is_special_about && !searching && !is_home &&
                            !is_search && !is_privacy && !is_containers;

    const float sy = -fScroll.offset;
    float content_bottom = 0.0f;

    // ---- 1. about:newtab (Firefox Home) ----
    if (is_newtab) {
      const float col_w = std::min(740.0f, std::max(320.0f, width - 72.0f));
      const float col_x = (width - col_w) * 0.5f;
      float cy = std::max(40.0f, height * 0.08f);

      fNewtabTitle.setColour(p.text);
      fNewtabTitle.apply({.anchor = scene::anchor::kTopCentre,
                          .origin = scene::anchor::kTopCentre,
                          .x = 0.0f,
                          .y = cy + sy,
                          .visible = true});
      cy += 42.0f;
      fNewtabSub.setText(
          std::string("Firefox ") + std::string(era_name(state.era)) +
          "  -  Search: " +
          std::string(search_engine_name(state.prefs.search_engine)) +
          "  -  ETP: " +
          std::string(tracking_level_name(state.prefs.tracking_protection)));
      fNewtabSub.setColour(p.text_muted);
      fNewtabSub.apply({.anchor = scene::anchor::kTopCentre,
                        .origin = scene::anchor::kTopCentre,
                        .x = 0.0f,
                        .y = cy + sy,
                        .visible = true});
      cy += 38.0f;

      if (state.prefs.home_show_search) {
        const float sb_w = std::min(600.0f, col_w);
        const float sb_h = 46.0f;
        const float sb_x = (width - sb_w) * 0.5f;
        const float sb_y = cy + sy;
        const float sb_cy = sb_y + sb_h * 0.5f;
        fNewtabSearchBox.apply(
            {.anchor = scene::anchor::kTopLeft,
             .x = sb_x,
             .y = sb_y,
             .width = sb_w,
             .height = sb_h,
             .relativeSize = scene::axes::kNone,
             .cornerRadius = std::max(m.urlbar_radius, 8.0f),
             .background = ff_input_bg(dark),
             .border = scene::Border{.colour = ff_input_border(dark),
                                     .width = 1.0f},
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
        cy += sb_h + 34.0f;
      }

      if (state.prefs.home_show_shortcuts) {
        fNewtabShortcutsLabel.setColour(p.text_dim);
        fNewtabShortcutsLabel.apply({.anchor = scene::anchor::kTopLeft,
                                     .x = col_x,
                                     .y = cy + sy,
                                     .visible = true});
        cy += 26.0f;
        struct tile_def {
          nodes::IconShape icon;
          colour col;
          std::string label;
          request act;
        };
        std::vector<tile_def> tiles;
        tiles.reserve(8);
        for (const auto &bm : state.bookmarks) {
          if (tiles.size() >= 6) break;
          tiles.push_back({icons::globe(), p.accent, bm.title, navigate{bm.url}});
        }
        tiles.push_back({icons::settings(), p.icon, "Settings", open_settings{}});
        if (tiles.size() < 8)
          tiles.push_back({icons::shield(), p.accent, "about:config", open_about_config{}});
        const int cols = col_w >= 540.0f ? 4 : 2;
        const float tile_gap = 14.0f;
        const float tile_w = (col_w - tile_gap * static_cast<float>(cols - 1)) /
                             static_cast<float>(cols);
        const float tile_h = 92.0f;
        int rows = 0;
        for (std::size_t i = 0; i < tiles.size() && i < fShortcuts.size(); ++i) {
          const int c = static_cast<int>(i) % cols;
          const int r = static_cast<int>(i) / cols;
          rows = std::max(rows, r + 1);
          fShortcuts[i].configure(
              sink, p, m, std::move(tiles[i].icon), tiles[i].col,
              std::move(tiles[i].label), std::move(tiles[i].act),
              col_x + static_cast<float>(c) * (tile_w + tile_gap),
              cy + static_cast<float>(r) * (tile_h + 12.0f) + sy, tile_w,
              tile_h);
        }
        cy += static_cast<float>(rows) * (tile_h + 12.0f) + 18.0f;
      }

      if (state.prefs.home_show_recent && !state.history_log.empty()) {
        fNewtabRecentLabel.setColour(p.text_dim);
        fNewtabRecentLabel.apply({.anchor = scene::anchor::kTopLeft,
                                  .x = col_x,
                                  .y = cy + sy,
                                  .visible = true});
        cy += 26.0f;
        const float card_gap = 12.0f;
        const float card_w = (col_w - card_gap) * 0.5f;
        const float card_h = 54.0f;
        const std::size_t rcount =
            std::min<std::size_t>(state.history_log.size(), fRecentCards.size());
        for (std::size_t i = 0; i < rcount; ++i) {
          const int c = static_cast<int>(i) % 2;
          const int r = static_cast<int>(i) / 2;
          fRecentCards[i].configure(
              sink, p, m, state.history_log[i].title, state.history_log[i].url,
              col_x + static_cast<float>(c) * (card_w + card_gap),
              cy + static_cast<float>(r) * (card_h + 10.0f) + sy, card_w,
              card_h);
        }
        const int rrows = static_cast<int>((rcount + 1) / 2);
        cy += static_cast<float>(rrows) * (card_h + 10.0f) + 22.0f;
      }

      const std::string meta_txt =
          std::string("Profile: ") +
          (state.ephemeral_mode ? "Ephemeral RAM-only" : "Persistent") +
          "   |   Customize Home, Search & Privacy...";
      const float meta_w =
          std::min(col_w, measure_ui_text(meta_txt, 12.0f) + 32.0f);
      fNewtabMetaBtn.configure(
          sink, set_prefs_section{"home"}, meta_txt, 12.0f,
          (width - meta_w) * 0.5f, cy + sy, meta_w, 32.0f, m.button_radius,
          p.viewport_card_bg, p.button_hover_bg, p.text_dim,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      content_bottom = cy + 64.0f;
      if (fScroll.update_extents(height, content_bottom))
        this->markDamaged();
      fScroll.configure_thumb(fThumb, p.text_muted, width, true);
      return;
    }

    // ---- Shared Classic Firefox Settings Geometry (680px column) ----
    const float body_x = 32.0f;
    const float body_w =
        std::min(680.0f, std::max(280.0f, width - body_x * 2.0f - 14.0f));
    float cy = 14.0f;
    std::size_t div_idx = 0;
    const auto place_divider = [&]() {
      if (div_idx < fDividers.size()) {
        fDividers[div_idx].setColour(p.chrome_separator);
        fDividers[div_idx].apply({.anchor = scene::anchor::kTopLeft,
                                  .x = body_x,
                                  .y = cy + sy,
                                  .width = body_w,
                                  .height = 1.0f,
                                  .relativeSize = scene::axes::kNone,
                                  .visible = true});
        ++div_idx;
      }
      cy += 20.0f;
    };
    const auto place_h2 = [&](nodes::Text &t) {
      t.setColour(p.text);
      t.apply({.anchor = scene::anchor::kTopLeft,
               .x = body_x,
               .y = cy + sy,
               .visible = true});
      cy += 28.0f;
    };
    const auto place_ff_btn = [&](text_pill_button &btn, std::string lbl,
                                  request act, float bx, float by, float bw,
                                  float bh = 30.0f, bool accent_sel = false) {
      btn.configure(
          sink, std::move(act), std::move(lbl), 12.5f, bx, by + sy, bw, bh,
          4.0f, accent_sel ? p.button_checked_bg : ff_btn_bg(dark),
          ff_btn_hover(dark), accent_sel ? p.accent : p.text,
          scene::Border{.colour = accent_sel ? p.accent : ff_input_border(dark),
                        .width = accent_sel ? 1.5f : 1.0f},
          true);
    };
    const auto style_input = [&](widgets::Theme &th) {
      th.fSurface = ff_input_bg(dark);
      th.fText = p.text;
      th.fTextDim = p.text_dim;
      th.fTextFaint = p.text_muted;
      th.fAccent = p.accent;
      th.fCorner = 0.0f;
      th.fFontSize = 13.0f;
      th.fPaddingX = 6.0f;
    };

    if (searching) {
      fHeading.setText("Search Results");
    } else if (is_config) {
      fHeading.setText("Advanced Preferences (about:config)");
    } else if (is_addons) {
      fHeading.setText("Manage Your Extensions");
    } else if (is_home) {
      fHeading.setText("Home");
    } else if (is_search) {
      fHeading.setText("Search");
    } else if (is_privacy) {
      fHeading.setText("Privacy & Security");
    } else if (is_containers) {
      fHeading.setText("Multi-Account Containers");
    } else {
      fHeading.setText("General");
    }
    fHeading.setColour(p.text);
    fHeading.apply({.anchor = scene::anchor::kTopLeft,
                    .x = body_x,
                    .y = cy + sy,
                    .visible = true});
    cy += 36.0f;

    // ---- 2. Cross-Category "Find in Settings" Results ----
    if (searching) {
      struct s_item {
        const char *cat;
        const char *sec_key;
        const char *label;
        const char *keywords;
        std::string val;
        const char *act_lbl;
        request act;
      };
      const auto onoff = [](bool b) -> std::string { return b ? "On" : "Off"; };
      std::vector<s_item> catalog{
          {"General > Startup", "general", "Open previous windows and tabs",
           "startup session restore tabs", onoff(state.prefs.restore_session),
           "Toggle", toggle_pref_restore_session{}},
          {"General > Tabs", "general", "Open links in tabs instead of new windows",
           "tabs links target blank", onoff(state.prefs.open_links_in_tabs),
           "Toggle", toggle_pref_open_links_in_tabs{}},
          {"General > Tabs", "general", "Switch to new tabs immediately",
           "tabs focus background", onoff(state.prefs.switch_to_new_tabs),
           "Toggle", toggle_pref_switch_to_new_tabs{}},
          {"General > Tabs", "general", "Confirm before closing multiple tabs",
           "tabs close confirm", onoff(state.prefs.confirm_close_multiple_tabs),
           "Toggle", toggle_pref_confirm_close_tabs{}},
          {"General > Tabs", "general", "Enable Container Tabs",
           "containers multi account isolate", onoff(state.prefs.enable_container_tabs),
           "Toggle", toggle_pref_container_tabs{}},
          {"General > Browser Layout", "general", "Vertical Tabs (Sidebar)",
           "vertical horizontal tabs layout sidebar", onoff(state.vertical_tabs),
           "Toggle", toggle_vertical_tabs{}},
          {"General > Browser Layout", "general", "Show Bookmarks Toolbar",
           "bookmarks bar toolbar", onoff(state.show_bookmarks_bar),
           "Toggle", toggle_bookmarks_bar{}},
          {"General > Language & Appearance", "general", "Website appearance (Dark / Light)",
           "theme color scheme dark light", std::string(scheme_name(state.scheme)),
           "Toggle", toggle_scheme{}},
          {"General > Language & Appearance", "general", "Fonts (Advanced font settings)",
           "fonts typography sans serif mono minimum size",
           state.prefs.default_font_family + " " + std::to_string(state.prefs.default_font_size) + "px",
           "Advanced...", open_prefs_dialog{prefs_dialog::fonts}},
          {"General > Language & Appearance", "general", "Default page zoom",
           "zoom scale magnification", std::to_string(state.prefs.default_zoom_percent) + "%",
           "+10%", set_default_zoom{+10}},
          {"General > Language & Appearance", "general", "Preferred language (Accept-Language)",
           "language locale russian english intl", state.prefs.accept_languages,
           "Choose...", open_prefs_dialog{prefs_dialog::languages}},
          {"General > Language & Appearance", "general", "Check your spelling as you type",
           "spellcheck spelling dictionary", onoff(state.prefs.spellcheck_enabled),
           "Toggle", toggle_pref_spellcheck{}},
          {"General > Downloads", "general", "Always ask where to save files",
           "downloads folder save ask", onoff(state.prefs.downloads_always_ask),
           "Toggle", set_downloads_always_ask{!state.prefs.downloads_always_ask}},
          {"General > Performance", "general", "Use recommended performance settings",
           "performance hardware acceleration gpu", onoff(state.prefs.use_recommended_performance),
           "Toggle", toggle_pref_recommended_perf{}},
          {"General > Browsing", "general", "Use autoscrolling",
           "browsing autoscroll middle click", onoff(state.prefs.browsing_autoscroll),
           "Toggle", toggle_pref_autoscroll{}},
          {"General > Browsing", "general", "Use smooth scrolling",
           "browsing smooth scroll wheel", onoff(state.prefs.browsing_smooth_scroll),
           "Toggle", toggle_pref_smooth_scroll{}},
          {"General > Browsing", "general", "Caret browsing (cursor keys navigate pages)",
           "browsing caret keyboard accessibility", onoff(state.prefs.caret_browsing),
           "Toggle", toggle_pref_caret_browsing{}},
          {"General > Network Settings", "general", "Connection Settings (Proxy, SOCKS5, PAC, No proxy)",
           "network proxy socks5 http https pac tor manual connection settings",
           std::string(proxy_mode_name(state.prefs.proxy_mode)),
           "Settings...", open_prefs_dialog{prefs_dialog::connection}},
          {"Privacy & Security > DNS over HTTPS", "privacy", "DNS over HTTPS (DoH) protection",
           "network dns doh cloudflare quad9 mullvad nextdns", std::string(doh_mode_name(state.prefs.doh_mode)),
           "Cycle", set_doh_mode{(state.prefs.doh_mode + 1) % 4}},
          {"Home", "home", "New tabs open Firefox Home vs Blank Page",
           "home newtab blank startup", state.prefs.newtab_use_home ? "Firefox Home" : "Blank",
           "Toggle", toggle_pref_newtab_use_home{}},
          {"Home", "home", "Firefox Home: Web Search / Shortcuts / Recent",
           "home newtab shortcuts recent", onoff(state.prefs.home_show_shortcuts),
           "Toggle", toggle_pref_home_show_shortcuts{}},
          {"Search", "search", "Default Search Engine",
           "search engine duckduckgo startpage brave kagi wikipedia google",
           std::string(search_engine_name(state.prefs.search_engine)),
           "Cycle", cycle_search_engine{}},
          {"Search", "search", "Add separate Search bar in toolbar",
           "search bar toolbar address", onoff(state.prefs.separate_search_bar),
           "Toggle", toggle_pref_separate_search_bar{}},
          {"Search", "search", "Address Bar suggestions (history / bookmarks / tabs)",
           "search suggest megabar autocomplete shortcuts @ddg @wiki",
           onoff(state.prefs.suggest_history), "Toggle", toggle_pref_suggest_history{}},
          {"Privacy & Security > ETP", "privacy", "Enhanced Tracking Protection (Standard / Strict / Custom)",
           "privacy tracking protection etp trackers ads",
           std::string(tracking_level_name(state.prefs.tracking_protection)),
           "Cycle", set_tracking_protection{(state.prefs.tracking_protection % 3) + 1}},
          {"Privacy & Security", "privacy", "Global Privacy Control (Sec-GPC: 1)",
           "privacy gpc sell share", onoff(state.prefs.send_gpc),
           "Toggle", toggle_pref_send_gpc{}},
          {"Privacy & Security", "privacy", "Do Not Track (DNT: 1)",
           "privacy dnt header", onoff(state.prefs.send_dnt),
           "Toggle", toggle_pref_send_dnt{}},
          {"Privacy & Security", "privacy", "Cross-site Referer policy",
           "privacy referer origin strip", std::string(referer_policy_name(state.prefs.trim_referer)),
           "Cycle", set_referer_policy{(state.prefs.trim_referer + 1) % 3}},
          {"Privacy & Security > Cookies", "privacy", "Block third-party cookies",
           "cookies third party cross site", onoff(state.prefs.block_third_party_cookies),
           "Toggle", toggle_pref_block_3p_cookies{}},
          {"Privacy & Security > Cookies", "privacy", "Delete cookies and site data on close",
           "cookies clear close exit", onoff(state.prefs.clear_cookies_on_close),
           "Toggle", toggle_pref_clear_cookies_on_close{}},
          {"Privacy & Security > Cookies", "privacy", "Clear Cookies & Site Data",
           "cookies clear wipe delete data cache", "SubDialog", "Clear Data...",
           open_prefs_dialog{prefs_dialog::clear_data, false}},
          {"Privacy & Security > History", "privacy", "History mode (Remember / Never / Custom)",
           "history remember clear close", std::string(history_mode_name(state.prefs.history_mode)),
           "Cycle", cycle_history_mode{}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Location (Geolocation)",
           "permissions location geolocation gps", std::string(permission_value_name(state.prefs.perm_geolocation)),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_location}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Camera",
           "permissions camera webcam video", std::string(permission_value_name(state.prefs.perm_camera)),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_camera}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Microphone",
           "permissions microphone mic audio", std::string(permission_value_name(state.prefs.perm_microphone)),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_microphone}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Notifications",
           "permissions notifications push", std::string(permission_value_name(state.prefs.perm_notifications)),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_notifications}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Autoplay media",
           "permissions autoplay sound video", std::string(autoplay_policy_name(state.prefs.perm_autoplay)),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_autoplay}},
          {"Privacy & Security > Permissions", "privacy", "Permission: Images (Format & Extension Blocking)",
           "permissions images pictures webp avif gif svg png jpeg jpg bmp ico heic jxl extension format mime block",
           image_blocking_summary(state.prefs),
           "Settings...", open_prefs_dialog{prefs_dialog::perm_images}},
          {"Privacy & Security > Permissions", "privacy", "Block pop-up windows",
           "permissions popup window open", onoff(state.prefs.block_popups),
           "Toggle", toggle_pref_block_popups{}},
          {"Privacy & Security > Permissions", "privacy", "Enable JavaScript",
           "permissions javascript js script", onoff(state.prefs.javascript_enabled),
           "Toggle", toggle_pref_javascript{}},
          {"Privacy & Security > Security", "privacy", "HTTPS-Only Mode",
           "security https only ssl tls upgrade", onoff(state.prefs.https_only),
           "Toggle", toggle_pref_https_only{}},
          {"Privacy & Security > Passwords", "privacy", "Use a Primary Password (Autonomous Local Vault)",
           "primary master password vault encrypt keyring kwallet gnome",
           state.vault_present ? (state.vault_unlocked ? "Unlocked" : "Locked") : "Off",
           state.vault_present ? "Change..." : "Set...",
           open_primary_password_dialog{state.vault_present ? 1 : 0}},
          {"Privacy & Security > Fingerprinting", "privacy", "Cromite / RFP Anti-Fingerprinting (Canvas, WebGL, Audio, Hardware)",
           "fingerprint canvas webgl audio noise hardware concurrency timezone utc cromite rfp",
           onoff(state.prefs.fp_resist_fingerprinting),
           "Toggle", toggle_pref_fp_rfp{}},
          {"Privacy & Security > Certificates", "privacy", "Profile-Local NSS Certificate Store (ignore ~/.pki/nssdb)",
           "certificates certdb nss nssdb pki tls autonomous profile",
           onoff(state.prefs.isolate_nss_certdb),
           "View...", open_prefs_dialog{prefs_dialog::certificates}},
          {"Privacy & Security", "privacy", "Prevent WebRTC local IP leaks",
           "webrtc udp ip leak vpn", onoff(state.prefs.webrtc_disable_non_proxied_udp),
           "Toggle", toggle_pref_webrtc_leak{}},
          {"Containers", "containers", "Manage Multi-Account Containers",
           "containers personal work banking shopping", "4 contexts",
           "Open", set_prefs_section{"containers"}},
          {"Extensions & Themes", "general", "Firefox Add-ons Manager (about:addons — .xpi MV2/MV3)",
           "extensions addons xpi firefox ublock dark reader webextension browser",
           std::to_string(state.extensions.size()) + " installed",
           "Open", open_addons{}},
      };

      std::size_t shown = 0;
      for (const auto &it : catalog) {
        if (shown >= fSearchResultRows.size()) break;
        if (!contains_ci(it.label, find_query) &&
            !contains_ci(it.cat, find_query) &&
            !contains_ci(it.keywords, find_query) &&
            !contains_ci(it.val, find_query))
          continue;
        fSearchResultRows[shown].configure(
            sink, p, it.cat, it.label, it.val, it.act_lbl, it.act, it.sec_key,
            body_x, cy + 28.0f + static_cast<float>(shown) * 46.0f + sy, body_w);
        ++shown;
      }
      fSearchResultsSummary.setText(
          shown == 0
              ? ("Sorry! There are no results in Settings for \"" + find_query +
                 "\". Try about:config for all 66 preferences.")
              : ("Showing " + std::to_string(shown) + " matching setting" +
                 (shown == 1 ? "" : "s") + " across all categories:"));
      fSearchResultsSummary.setColour(p.text_muted);
      fSearchResultsSummary.apply({.anchor = scene::anchor::kTopLeft,
                                   .x = body_x,
                                   .y = cy + sy,
                                   .maxWidth = body_w,
                                   .visible = true});
      content_bottom = cy + 36.0f + static_cast<float>(shown) * 46.0f + 24.0f;
    }

    // ---- 3. GENERAL (Exact Classic Firefox Structure) ----
    if (is_general) {
      // 3.1 Startup
      place_h2(fGenStartupTitle);
      fOptRestoreSession.configure(
          sink, p, dark, "Open previous windows and tabs", "",
          state.prefs.restore_session, toggle_pref_restore_session{}, body_x,
          cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      // 3.2 Tabs
      place_h2(fGenTabsTitle);
      fOptOpenLinksInTabs.configure(
          sink, p, dark, "Open links in tabs instead of new windows", "",
          state.prefs.open_links_in_tabs, toggle_pref_open_links_in_tabs{},
          body_x, cy + sy, body_w);
      cy += 32.0f;
      fOptSwitchToNewTabs.configure(
          sink, p, dark,
          "When you open a link, image or media in a new tab, switch to it immediately",
          "", state.prefs.switch_to_new_tabs, toggle_pref_switch_to_new_tabs{},
          body_x, cy + sy, body_w);
      cy += 32.0f;
      fOptConfirmCloseTabs.configure(
          sink, p, dark, "Confirm before closing multiple tabs", "",
          state.prefs.confirm_close_multiple_tabs,
          toggle_pref_confirm_close_tabs{}, body_x, cy + sy, body_w);
      cy += 32.0f;
      fOptEnableContainers.configure(
          sink, p, dark, "Enable Container Tabs",
          "Separate cookies and storage per container (Personal, Work, Banking, Shopping).",
          state.prefs.enable_container_tabs, toggle_pref_container_tabs{},
          body_x, cy + sy, body_w - 118.0f);
      place_ff_btn(fContainerSettingsBtn, "Settings...",
                   set_prefs_section{"containers"}, body_x + body_w - 108.0f,
                   cy + 5.0f, 108.0f, 30.0f);
      cy += 54.0f;
      place_divider();

      // 3.3 Browser Layout (Firefox 136+)
      place_h2(fGenLayoutTitle);
      fRadHorizTabs.configure(
          sink, p, dark, "Horizontal tabs",
          "Display tabs at the top of the browser window.", !state.vertical_tabs,
          set_vertical_tabs{false}, body_x, cy + sy, body_w);
      cy += 44.0f;
      fRadVertTabs.configure(
          sink, p, dark, "Vertical tabs",
          "Display tabs on the side of the browser in the revamped Firefox sidebar.",
          state.vertical_tabs, set_vertical_tabs{true}, body_x, cy + sy, body_w);
      cy += 46.0f;
      fOptShowBookmarksBar.configure(
          sink, p, dark, "Show Bookmarks Toolbar (Ctrl+Shift+B)", "",
          state.show_bookmarks_bar, toggle_bookmarks_bar{}, body_x, cy + sy,
          body_w);
      cy += 38.0f;

      fEraSubLabel.setColour(p.text_dim);
      fEraSubLabel.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = cy + sy,
                          .visible = true});
      cy += 24.0f;
      const float ew = (body_w - 24.0f) * 0.25f;
      place_ff_btn(fEraProton, "Proton (136+)", set_era{ui_era::proton}, body_x,
                   cy, ew, 30.0f, state.era == ui_era::proton);
      place_ff_btn(fEraNova, "Nova (2026)", set_era{ui_era::nova},
                   body_x + (ew + 8.0f), cy, ew, 30.0f,
                   state.era == ui_era::nova);
      place_ff_btn(fEraPhoton, "Photon (57-88)", set_era{ui_era::photon},
                   body_x + 2.0f * (ew + 8.0f), cy, ew, 30.0f,
                   state.era == ui_era::photon);
      place_ff_btn(fEraAustralis, "Australis (29-56)",
                   set_era{ui_era::australis}, body_x + 3.0f * (ew + 8.0f), cy,
                   ew, 30.0f, state.era == ui_era::australis);
      cy += 38.0f;
      place_ff_btn(fDensityCompact, "Compact", set_density{ui_density::compact},
                   body_x, cy, 92.0f, 28.0f,
                   state.density == ui_density::compact);
      place_ff_btn(fDensityNormal, "Normal", set_density{ui_density::normal},
                   body_x + 100.0f, cy, 92.0f, 28.0f,
                   state.density == ui_density::normal);
      place_ff_btn(fDensityTouch, "Touch", set_density{ui_density::touch},
                   body_x + 200.0f, cy, 92.0f, 28.0f,
                   state.density == ui_density::touch);
      cy += 42.0f;
      place_divider();

      // 3.4 Language and Appearance
      place_h2(fGenAppearTitle);
      fAppearThemeSub.setColour(p.text);
      fAppearThemeSub.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x,
                             .y = cy + sy,
                             .visible = true});
      cy += 24.0f;
      fRadThemeDark.configure(sink, p, dark, "Dark", "",
                              state.scheme == color_scheme::dark,
                              set_scheme{color_scheme::dark}, body_x, cy + sy,
                              150.0f);
      fRadThemeLight.configure(sink, p, dark, "Light", "",
                               state.scheme == color_scheme::light,
                               set_scheme{color_scheme::light},
                               body_x + 166.0f, cy + sy, 150.0f);
      cy += 38.0f;

      fFontsSub.setColour(p.text);
      fFontsSub.apply({.anchor = scene::anchor::kTopLeft,
                       .x = body_x,
                       .y = cy + sy,
                       .visible = true});
      cy += 24.0f;
      fFontFamilyLbl.setColour(p.text_dim);
      fFontFamilyLbl.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x,
                            .y = cy + 7.0f + sy,
                            .visible = true});
      fFontFamilyDrop.configure(sink, p, state.prefs.default_font_family,
                                cycle_default_font_family{}, body_x + 96.0f,
                                cy + sy, 180.0f, 30.0f);
      fFontSizeLbl.setColour(p.text_dim);
      fFontSizeLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x + 292.0f,
                          .y = cy + 7.0f + sy,
                          .visible = true});
      fFontSizeDrop.configure(sink, p,
                              std::to_string(state.prefs.default_font_size),
                              cycle_default_font_size{}, body_x + 330.0f,
                              cy + sy, 76.0f, 30.0f);
      place_ff_btn(fFontsAdvancedBtn, "Advanced...",
                   open_prefs_dialog{prefs_dialog::fonts},
                   body_x + body_w - 114.0f, cy, 114.0f, 30.0f);
      cy += 42.0f;

      fZoomSub.setColour(p.text);
      fZoomSub.apply({.anchor = scene::anchor::kTopLeft,
                      .x = body_x,
                      .y = cy + sy,
                      .visible = true});
      cy += 24.0f;
      fZoomLbl.setColour(p.text_dim);
      fZoomLbl.apply({.anchor = scene::anchor::kTopLeft,
                      .x = body_x,
                      .y = cy + 7.0f + sy,
                      .visible = true});
      place_ff_btn(fZoomOutBtn, "-", set_default_zoom{-10}, body_x + 96.0f, cy,
                   34.0f, 30.0f);
      place_ff_btn(fZoomValBtn,
                   std::to_string(state.prefs.default_zoom_percent) + "%",
                   set_default_zoom{0}, body_x + 136.0f, cy, 74.0f, 30.0f,
                   true);
      place_ff_btn(fZoomInBtn, "+", set_default_zoom{+10}, body_x + 216.0f, cy,
                   34.0f, 30.0f);
      cy += 38.0f;
      fOptZoomTextOnly.configure(sink, p, dark, "Zoom text only", "",
                                 state.prefs.zoom_text_only,
                                 toggle_pref_zoom_text_only{}, body_x, cy + sy,
                                 body_w);
      cy += 38.0f;

      fLangSub.setColour(p.text);
      fLangSub.apply({.anchor = scene::anchor::kTopLeft,
                      .x = body_x,
                      .y = cy + sy,
                      .visible = true});
      cy += 24.0f;
      fLangLbl.setColour(p.text_dim);
      fLangLbl.apply({.anchor = scene::anchor::kTopLeft,
                      .x = body_x,
                      .y = cy + 2.0f + sy,
                      .maxWidth = std::max(120.0f, body_w - 124.0f),
                      .visible = true});
      fLangCurrentVal.setText(
          std::string("Current: ") +
          std::string(language_label(state.prefs.accept_languages)) + "  [" +
          state.prefs.accept_languages + "]");
      fLangCurrentVal.setColour(p.text_muted);
      fLangCurrentVal.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x,
                             .y = cy + 20.0f + sy,
                             .maxWidth = std::max(120.0f, body_w - 124.0f),
                             .visible = true});
      place_ff_btn(fLangChooseBtn, "Choose...",
                   open_prefs_dialog{prefs_dialog::languages},
                   body_x + body_w - 108.0f, cy + 4.0f, 108.0f, 30.0f);
      cy += 44.0f;
      fOptSpellcheck.configure(sink, p, dark, "Check your spelling as you type",
                               "", state.prefs.spellcheck_enabled,
                               toggle_pref_spellcheck{}, body_x, cy + sy,
                               body_w);
      cy += 38.0f;
      place_divider();

      // 3.5 Files and Applications (Downloads)
      place_h2(fGenFilesTitle);
      fDownloadsSub.setColour(p.text);
      fDownloadsSub.apply({.anchor = scene::anchor::kTopLeft,
                           .x = body_x,
                           .y = cy + sy,
                           .visible = true});
      cy += 24.0f;
      fRadDlSaveTo.configure(sink, p, dark, "Save files to", "",
                             !state.prefs.downloads_always_ask,
                             set_downloads_always_ask{false}, body_x, cy + sy,
                             132.0f);
      if (fSyncedDownloadsDir != state.prefs.downloads_dir &&
          !fDownloadsDirInput.fState.focused()) {
        fDownloadsDirInput.setText(state.prefs.downloads_dir);
        fSyncedDownloadsDir = state.prefs.downloads_dir;
      }
      const float dl_x = body_x + 136.0f;
      const float dl_w = std::max(140.0f, body_w - 136.0f);
      fDownloadsInputBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = dl_x,
           .y = cy + sy,
           .width = dl_w,
           .height = 30.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 4.0f,
           .background = ff_input_bg(dark),
           .border = scene::Border{.colour = ff_input_border(dark),
                                   .width = 1.0f},
           .visible = true});
      widgets::Theme dl_th{};
      style_input(dl_th);
      fDownloadsDirInput.setTheme(dl_th);
      fDownloadsDirInput.setFontSize(13.0f);
      fDownloadsDirInput.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = dl_x + 4.0f,
           .y = textarea_top_for_center(cy + 15.0f + sy, 13.0f),
           .width = dl_w - 8.0f,
           .relativeSize = scene::axes::kNone,
           .background = 0u,
           .visible = true});
      cy += 36.0f;
      place_ff_btn(fDlPresetDownloads, "~/Downloads",
                   set_downloads_dir{"~/Downloads"}, dl_x, cy, 112.0f, 26.0f,
                   state.prefs.downloads_dir == "~/Downloads");
      place_ff_btn(fDlPresetDesktop, "~/Desktop",
                   set_downloads_dir{"~/Desktop"}, dl_x + 120.0f, cy, 100.0f,
                   26.0f, state.prefs.downloads_dir == "~/Desktop");
      place_ff_btn(fDlPresetTmp, "/tmp", set_downloads_dir{"/tmp"},
                   dl_x + 228.0f, cy, 72.0f, 26.0f,
                   state.prefs.downloads_dir == "/tmp");
      cy += 34.0f;
      fRadDlAlwaysAsk.configure(sink, p, dark,
                                "Always ask you where to save files", "",
                                state.prefs.downloads_always_ask,
                                set_downloads_always_ask{true}, body_x, cy + sy,
                                body_w);
      cy += 38.0f;
      place_divider();

      // 3.6 Performance (Authentic Firefox section)
      place_h2(fGenPerfTitle);
      fOptRecPerf.configure(
          sink, p, dark, "Use recommended performance settings",
          "These settings are tailored to your computer's hardware and operating system.",
          state.prefs.use_recommended_performance,
          toggle_pref_recommended_perf{}, body_x, cy + sy, body_w);
      cy += 46.0f;
      if (!state.prefs.use_recommended_performance) {
        fOptHwAccel.configure(sink, p, dark,
                              "Use hardware acceleration when available", "",
                              state.prefs.hardware_acceleration,
                              toggle_pref_hw_accel{}, body_x + 24.0f, cy + sy,
                              body_w - 24.0f);
        cy += 32.0f;
      }
      cy += 6.0f;
      place_divider();

      // 3.7 Browsing
      place_h2(fGenBrowsingTitle);
      fOptAutoscroll.configure(sink, p, dark, "Use autoscrolling", "",
                               state.prefs.browsing_autoscroll,
                               toggle_pref_autoscroll{}, body_x, cy + sy,
                               body_w);
      cy += 30.0f;
      fOptSmoothScroll.configure(sink, p, dark, "Use smooth scrolling", "",
                                 state.prefs.browsing_smooth_scroll,
                                 toggle_pref_smooth_scroll{}, body_x, cy + sy,
                                 body_w);
      cy += 30.0f;
      fOptCaretBrowsing.configure(
          sink, p, dark,
          "Always use the cursor keys to navigate within pages", "",
          state.prefs.caret_browsing, toggle_pref_caret_browsing{}, body_x,
          cy + sy, body_w);
      cy += 30.0f;
      fOptFindAsYouType.configure(sink, p, dark,
                                  "Search for text when you start typing", "",
                                  state.prefs.find_as_you_type,
                                  toggle_pref_find_as_you_type{}, body_x,
                                  cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      // 3.8 Network Settings (Authentic 1:1 Firefox summary + Settings... SubDialog button)
      place_h2(fGenNetworkTitle);
      fNetSettingsDesc.setColour(p.text);
      fNetSettingsDesc.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x,
                              .y = cy + 2.0f + sy,
                              .maxWidth = std::max(120.0f, body_w - 124.0f),
                              .visible = true});
      fNetSettingsStatus.setText("Active: " + proxy_summary_line(state.prefs));
      fNetSettingsStatus.setColour(p.text_muted);
      fNetSettingsStatus.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x,
                                .y = cy + 22.0f + sy,
                                .maxWidth = std::max(120.0f, body_w - 124.0f),
                                .visible = true});
      place_ff_btn(fNetSettingsBtn, "Settings...",
                   open_prefs_dialog{prefs_dialog::connection},
                   body_x + body_w - 110.0f, cy + 4.0f, 110.0f, 32.0f);
      content_bottom = cy + 72.0f;
    }

    // ---- 4. HOME (Exact Classic Firefox Structure) ----
    if (is_home) {
      place_h2(fHomeWindowsTitle);
      fHomepageLbl.setColour(p.text_dim);
      fHomepageLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = cy + 6.0f + sy,
                          .visible = true});
      if (fSyncedHomepage != state.prefs.homepage_url &&
          !fHomepageInput.fState.focused()) {
        fHomepageInput.setText(state.prefs.homepage_url);
        fSyncedHomepage = state.prefs.homepage_url;
      }
      const float hp_x = body_x + 210.0f;
      const float hp_w = std::max(180.0f, body_w - 210.0f);
      fHomepageInputBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = hp_x,
           .y = cy + sy,
           .width = hp_w,
           .height = 30.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 4.0f,
           .background = ff_input_bg(dark),
           .border = scene::Border{.colour = ff_input_border(dark),
                                   .width = 1.0f},
           .visible = true});
      widgets::Theme hp_th{};
      style_input(hp_th);
      fHomepageInput.setTheme(hp_th);
      fHomepageInput.setFontSize(13.0f);
      fHomepageInput.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = hp_x + 4.0f,
           .y = textarea_top_for_center(cy + 15.0f + sy, 13.0f),
           .width = hp_w - 8.0f,
           .relativeSize = scene::axes::kNone,
           .background = 0u,
           .visible = true});
      cy += 38.0f;
      place_ff_btn(fHomeUseCurrentBtn, "Use Current Page",
                   set_homepage_to_current{}, hp_x, cy, 134.0f, 28.0f);
      place_ff_btn(fHomePresetNewtab, "Firefox Home",
                   set_homepage_url{"about:newtab"}, hp_x + 142.0f, cy, 108.0f,
                   28.0f, state.prefs.homepage_url == "about:newtab");
      place_ff_btn(fHomePresetBlank, "Blank Page",
                   set_homepage_url{"about:blank"}, hp_x + 258.0f, cy, 94.0f,
                   28.0f, state.prefs.homepage_url == "about:blank");
      place_ff_btn(fHomeRestoreBtn, "Restore Defaults",
                   restore_home_defaults{}, hp_x + 360.0f, cy, 118.0f, 28.0f);
      cy += 42.0f;

      fNewtabsLbl.setColour(p.text_dim);
      fNewtabsLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy + 6.0f + sy,
                         .visible = true});
      fNewtabsDrop.configure(
          sink, p,
          state.prefs.newtab_use_home ? "Firefox Home (Default)" : "Blank Page",
          toggle_pref_newtab_use_home{}, hp_x, cy + sy, 230.0f, 30.0f);
      cy += 44.0f;
      place_divider();

      place_h2(fHomeContentTitle);
      fOptHomeSearch.configure(sink, p, dark, "Web Search", "",
                               state.prefs.home_show_search,
                               toggle_pref_home_show_search{}, body_x, cy + sy,
                               body_w);
      cy += 32.0f;
      fOptHomeShortcuts.configure(
          sink, p, dark, "Shortcuts", "Sites you save or visit.",
          state.prefs.home_show_shortcuts, toggle_pref_home_show_shortcuts{},
          body_x, cy + sy, body_w);
      cy += 46.0f;
      fOptHomeRecent.configure(
          sink, p, dark, "Recent activity",
          "A selection of recent sites and content.",
          state.prefs.home_show_recent, toggle_pref_home_show_recent{}, body_x,
          cy + sy, body_w);
      cy += 52.0f;
      place_ff_btn(fOpenNewtabPreviewBtn, "Open Firefox Home (about:newtab)",
                   navigate{"about:newtab"}, body_x, cy, 240.0f, 32.0f, true);
      content_bottom = cy + 64.0f;
    }

    // ---- 5. SEARCH (Exact Classic Firefox Structure) ----
    if (is_search) {
      place_h2(fSearchBarTitle);
      fRadSearchUnified.configure(
          sink, p, dark, "Use the address bar for search and navigation", "",
          !state.prefs.separate_search_bar, set_separate_search_bar{false},
          body_x, cy + sy, body_w);
      cy += 30.0f;
      fRadSearchSeparate.configure(
          sink, p, dark, "Add search bar in toolbar", "",
          state.prefs.separate_search_bar, set_separate_search_bar{true},
          body_x, cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      place_h2(fSearchEngineTitle);
      fSearchEngineSub.setColour(p.text_muted);
      fSearchEngineSub.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x,
                              .y = cy + sy,
                              .maxWidth = body_w,
                              .visible = true});
      cy += 22.0f;
      fSearchEngineDrop.configure(
          sink, p,
          std::string(search_engine_name(state.prefs.search_engine)),
          cycle_search_engine{}, body_x, cy + sy, 260.0f, 32.0f);
      cy += 46.0f;
      place_divider();

      place_h2(fSearchSuggestTitle);
      fOptSearchSuggestions.configure(
          sink, p, dark, "Provide search suggestions",
          "Off by default for privacy — prevents sending partial keystrokes to remote servers.",
          state.prefs.provide_search_suggestions,
          toggle_pref_search_suggestions{}, body_x, cy + sy, body_w);
      cy += 52.0f;
      place_divider();

      place_h2(fAddressBarSuggestTitle);
      fAddressBarSuggestSub.setColour(p.text_muted);
      fAddressBarSuggestSub.apply({.anchor = scene::anchor::kTopLeft,
                                   .x = body_x,
                                   .y = cy + sy,
                                   .visible = true});
      cy += 22.0f;
      fOptSuggestHistory.configure(sink, p, dark, "Browsing history", "",
                                   state.prefs.suggest_history,
                                   toggle_pref_suggest_history{}, body_x,
                                   cy + sy, body_w);
      cy += 30.0f;
      fOptSuggestBookmarks.configure(sink, p, dark, "Bookmarks", "",
                                     state.prefs.suggest_bookmarks,
                                     toggle_pref_suggest_bookmarks{}, body_x,
                                     cy + sy, body_w);
      cy += 30.0f;
      fOptSuggestTabs.configure(sink, p, dark, "Open tabs", "",
                                state.prefs.suggest_open_tabs,
                                toggle_pref_suggest_open_tabs{}, body_x,
                                cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      place_h2(fSearchShortcutsTitle);
      fSearchShortcutsSub.setColour(p.text_muted);
      fSearchShortcutsSub.apply({.anchor = scene::anchor::kTopLeft,
                                 .x = body_x,
                                 .y = cy + sy,
                                 .maxWidth = body_w,
                                 .visible = true});
      cy += 24.0f;
      struct sc_def {
        const char *key;
        const char *name;
        const char *kw;
      };
      static constexpr std::array<sc_def, 6> kSc{{
          {"duckduckgo", "DuckDuckGo", "@ddg"},
          {"startpage", "Startpage", "@sp"},
          {"brave", "Brave Search", "@brave"},
          {"kagi", "Kagi", "@kagi"},
          {"wikipedia", "Wikipedia", "@wiki"},
          {"google", "Google", "@google"},
      }};
      for (std::size_t i = 0; i < kSc.size(); ++i) {
        fShortcutRows[i].configure(
            sink, p, kSc[i].name, kSc[i].kw,
            state.prefs.search_engine == kSc[i].key,
            set_search_engine{kSc[i].key}, (i % 2) == 0, body_x, cy + sy,
            body_w);
        cy += 36.0f;
      }
      content_bottom = cy + 28.0f;
    }

    // ---- 6. PRIVACY & SECURITY (Exact Classic Firefox Structure) ----
    if (is_privacy) {
      place_h2(fPrivEtpTitle);
      fPrivEtpSub.setColour(p.text_muted);
      fPrivEtpSub.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy + sy,
                         .maxWidth = body_w,
                         .visible = true});
      cy += 24.0f;

      fEtpStandardCard.configure(
          sink, p, dark, "Standard",
          "Balanced for protection and performance. Pages will load normally.",
          "Blocks: Analytics & ad trackers  •  Telemetry beacons  •  <a ping> auditing",
          state.prefs.tracking_protection == 1, set_tracking_protection{1},
          body_x, cy + sy, body_w, 78.0f);
      cy += 86.0f;
      fEtpStrictCard.configure(
          sink, p, dark, "Strict",
          "Stronger protection, but may cause some sites or content to break.",
          "Blocks: All Standard trackers  •  Social pixels  •  3P cookies  •  Cross-site Referer",
          state.prefs.tracking_protection == 2, set_tracking_protection{2},
          body_x, cy + sy, body_w, 78.0f);
      cy += 86.0f;
      fEtpCustomCard.configure(
          sink, p, dark, "Custom",
          "Choose which trackers and scripts to block individually below.",
          "Configure: Tracking content  •  Cross-site cookies  •  <a ping>  •  WebRTC IP leak",
          state.prefs.tracking_protection == 3 ||
              state.prefs.tracking_protection == 0,
          set_tracking_protection{3}, body_x, cy + sy, body_w, 78.0f);
      cy += 84.0f;
      if (state.prefs.tracking_protection == 3 ||
          state.prefs.tracking_protection == 0) {
        fOptCustomTrackers.configure(
            sink, p, dark, "Tracking content (live Chromium network filter)", "",
            state.prefs.block_tracking_content,
            toggle_pref_block_tracking_content{}, body_x + 28.0f, cy + sy,
            body_w - 28.0f);
        cy += 30.0f;
        fOptCustom3pCookies.configure(
            sink, p, dark, "Cross-site tracking cookies (block third-party cookies)",
            "", state.prefs.block_third_party_cookies,
            toggle_pref_block_3p_cookies{}, body_x + 28.0f, cy + sy,
            body_w - 28.0f);
        cy += 30.0f;
        fOptCustomPings.configure(
            sink, p, dark, "Hyperlink auditing (<a ping> requests)", "",
            state.prefs.block_hyperlink_auditing, toggle_pref_block_pings{},
            body_x + 28.0f, cy + sy, body_w - 28.0f);
        cy += 30.0f;
        fOptCustomWebrtc.configure(
            sink, p, dark, "Prevent WebRTC local IP leaks (disable_non_proxied_udp)",
            "", state.prefs.webrtc_disable_non_proxied_udp,
            toggle_pref_webrtc_leak{}, body_x + 28.0f, cy + sy, body_w - 28.0f);
        cy += 34.0f;
      }
      cy += 6.0f;
      place_divider();

      // Website Privacy Preferences
      place_h2(fPrivWebTitle);
      fOptSendGpc.configure(
          sink, p, dark,
          "Tell websites not to sell or share my data (Global Privacy Control / Sec-GPC: 1)",
          "", state.prefs.send_gpc, toggle_pref_send_gpc{}, body_x, cy + sy,
          body_w);
      cy += 30.0f;
      fOptSendDnt.configure(
          sink, p, dark,
          "Send websites a \"Do Not Track\" request (DNT: 1)", "",
          state.prefs.send_dnt, toggle_pref_send_dnt{}, body_x, cy + sy, body_w);
      cy += 34.0f;
      fRefererSub.setColour(p.text_dim);
      fRefererSub.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy + sy,
                         .visible = true});
      cy += 22.0f;
      fRadRefDefault.configure(sink, p, dark, "Default browser referer", "",
                               state.prefs.trim_referer == 0,
                               set_referer_policy{0}, body_x, cy + sy, 200.0f);
      fRadRefOrigin.configure(sink, p, dark, "Origin only (cross-site)", "",
                              state.prefs.trim_referer == 1,
                              set_referer_policy{1}, body_x + 210.0f, cy + sy,
                              210.0f);
      fRadRefStrip.configure(sink, p, dark, "Strip all referers", "",
                             state.prefs.trim_referer == 2,
                             set_referer_policy{2}, body_x + 430.0f, cy + sy,
                             180.0f);
      cy += 38.0f;
      place_divider();

      // Cookies and Site Data
      place_h2(fPrivCookiesTitle);
      fProfilePathText.setText(
          state.ephemeral_mode
              ? "Profile: Ephemeral RAM-only session (--ephemeral)"
              : ("Profile directory: " + state.profile_dir));
      fProfilePathText.setColour(p.text_dim);
      fProfilePathText.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x,
                              .y = cy + sy,
                              .maxWidth = body_w,
                              .visible = true});
      cy += 20.0f;
      fProfileStatsText.setText(
          "Status: " + state.last_saved_status + "  •  Tabs: " +
          std::to_string(state.tabs.size()) + "  •  Bookmarks: " +
          std::to_string(state.bookmarks.size()) + "  •  History: " +
          std::to_string(state.history_log.size()));
      fProfileStatsText.setColour(p.text_muted);
      fProfileStatsText.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x,
                               .y = cy + sy,
                               .maxWidth = body_w,
                               .visible = true});
      cy += 24.0f;
      if (!state.privacy_feedback.empty()) {
        fPrivacyFeedbackText.setText(state.privacy_feedback);
        fPrivacyFeedbackText.setColour(p.accent);
        fPrivacyFeedbackText.apply({.anchor = scene::anchor::kTopLeft,
                                    .x = body_x,
                                    .y = cy + sy,
                                    .maxWidth = body_w,
                                    .visible = true});
        cy += 22.0f;
      }
      place_ff_btn(fClearAllBtn, "Clear Data...",
                   open_prefs_dialog{prefs_dialog::clear_data, false}, body_x,
                   cy, 118.0f, 30.0f);
      place_ff_btn(fClearCookiesBtn, "Clear Cookies", clear_cookies{"all"},
                   body_x + 126.0f, cy, 118.0f, 30.0f);
      if (!state.ephemeral_mode) {
        place_ff_btn(fSaveNowBtn, "Save Profile Now", save_profile_now{},
                     body_x + 252.0f, cy, 134.0f, 30.0f);
      }
      cy += 40.0f;
      fOptClearCookiesOnClose.configure(
          sink, p, dark,
          "Delete cookies and site data when Progressive Browser is closed", "",
          state.prefs.clear_cookies_on_close,
          toggle_pref_clear_cookies_on_close{}, body_x, cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      // Passwords & Autonomous Local Primary Password Vault (Firefox parity)
      place_h2(fPrivPassTitle);
      fPrivPassSub.setColour(p.text_muted);
      fPrivPassSub.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = cy + sy,
                          .maxWidth = body_w,
                          .visible = true});
      cy += 24.0f;
      const std::string vault_line =
          state.ephemeral_mode
              ? "Vault: Ephemeral RAM-only session (Zero OS Keyring)"
              : (state.vault_present
                     ? (state.vault_unlocked
                            ? "Vault: Unlocked  •  256-bit profile key active  (PBKDF2-310k + ChaCha20-Poly1305)"
                            : "Vault: Locked (vault.pbenc)  •  PBKDF2-310k + ChaCha20-Poly1305  •  Zero OS Keyring")
                     : std::string(
                           "Vault: No Primary Password set  •  Zero OS Keyring  •  Crypto RFC self-test: ") +
                           (state.vault_self_test_ok ? "PASS" : "FAIL"));
      fVaultStatusCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = cy + sy,
           .width = body_w,
           .height = 36.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 6.0f,
           .background = p.viewport_card_bg,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fVaultStatusText.setText(vault_line);
      fVaultStatusText.setColour(
          state.vault_present && state.vault_unlocked ? p.accent : p.text_dim);
      fVaultStatusText.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x + 14.0f,
                              .y = cy + 10.0f + sy,
                              .maxWidth = body_w - 28.0f,
                              .visible = true});
      cy += 44.0f;
      fOptPrimaryPassword.configure(
          sink, p, dark, "Use a Primary Password",
          "Protects local profile secrets and 256-bit engine encryption key in vault.pbenc without OS keyrings.",
          state.vault_present,
          open_primary_password_dialog{state.vault_present ? 2 : 0}, body_x,
          cy + sy, body_w);
      cy += 46.0f;
      if (!state.ephemeral_mode) {
        if (state.vault_present) {
          place_ff_btn(fChangePrimaryPwBtn, "Change Primary Password...",
                       open_primary_password_dialog{1}, body_x + 26.0f, cy,
                       194.0f, 30.0f);
          if (state.vault_unlocked) {
            place_ff_btn(fVaultLockToggleBtn, "Lock Vault", lock_vault{},
                         body_x + 228.0f, cy, 108.0f, 30.0f);
          } else {
            place_ff_btn(fVaultLockToggleBtn, "Unlock Vault...",
                         open_primary_password_dialog{3}, body_x + 228.0f, cy,
                         124.0f, 30.0f);
          }
          cy += 40.0f;
        }
      }
      place_divider();

      // History (Custom checkboxes only shown when "Use custom settings" is active!)
      place_h2(fPrivHistoryTitle);
      fHistoryModeLbl.setColour(p.text_dim);
      fHistoryModeLbl.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x,
                             .y = cy + 7.0f + sy,
                             .visible = true});
      fHistoryModeDrop.configure(
          sink, p, std::string(history_mode_name(state.prefs.history_mode)),
          cycle_history_mode{}, body_x + 178.0f, cy + sy, 250.0f, 30.0f);
      place_ff_btn(fClearHistBtn, "Clear History...",
                   open_prefs_dialog{prefs_dialog::clear_data, true},
                   body_x + body_w - 132.0f, cy, 132.0f, 30.0f);
      cy += 40.0f;
      if (state.prefs.history_mode == 2) {
        fOptSaveHistory.configure(sink, p, dark,
                                  "Remember browsing and download history", "",
                                  state.prefs.save_history,
                                  toggle_pref_save_history{}, body_x + 16.0f,
                                  cy + sy, body_w - 16.0f);
        cy += 30.0f;
        fOptClearHistOnClose.configure(
            sink, p, dark, "Clear history when Progressive Browser closes", "",
            state.prefs.clear_history_on_close,
            toggle_pref_clear_history_on_close{}, body_x + 16.0f, cy + sy,
            body_w - 16.0f);
        cy += 30.0f;
        fOptEphemeralCache.configure(
            sink, p, dark,
            "RAM-only Chromium engine cache (takes effect on restart)", "",
            state.prefs.ephemeral_engine_cache, toggle_pref_ephemeral_cache{},
            body_x + 16.0f, cy + sy, body_w - 16.0f);
        cy += 36.0f;
      }
      place_divider();

      // Permissions (Authentic Firefox Settings... SubDialog per permission!)
      place_h2(fPrivPermTitle);
      struct perm_def {
        const char *name;
        std::string sub;
        prefs_dialog dlg;
      };
      const std::array<perm_def, 7> pdefs{{
          {"Location",
           "Default: " +
               std::string(permission_value_name(state.prefs.perm_geolocation)) +
               "  —  Access your physical geolocation",
           prefs_dialog::perm_location},
          {"Camera",
           "Default: " +
               std::string(permission_value_name(state.prefs.perm_camera)) +
               "  —  Access video capture devices",
           prefs_dialog::perm_camera},
          {"Microphone",
           "Default: " +
               std::string(permission_value_name(state.prefs.perm_microphone)) +
               "  —  Access audio input devices",
           prefs_dialog::perm_microphone},
          {"Notifications",
           "Default: " +
               std::string(permission_value_name(state.prefs.perm_notifications)) +
               "  —  Send desktop notifications",
           prefs_dialog::perm_notifications},
          {"Autoplay",
           "Default: " +
               std::string(autoplay_policy_name(state.prefs.perm_autoplay)) +
               "  —  Automatic audio and video playback",
           prefs_dialog::perm_autoplay},
          {"Clipboard",
           "Default: " +
               std::string(permission_value_name(state.prefs.perm_clipboard)) +
               "  —  Read or write system clipboard",
           prefs_dialog::perm_clipboard},
          {"Images",
           image_blocking_summary(state.prefs) +
               "  —  Block images by format, MIME type, or file extension",
           prefs_dialog::perm_images},
      }};
      for (std::size_t i = 0; i < pdefs.size(); ++i) {
        fPermRows[i].configure(sink, p, dark, pdefs[i].name, pdefs[i].sub,
                               open_prefs_dialog{pdefs[i].dlg}, body_x, cy + sy,
                               body_w);
        cy += 48.0f;
      }
      cy += 8.0f;
      fOptBlockPopups.configure(sink, p, dark, "Block pop-up windows", "",
                                state.prefs.block_popups,
                                toggle_pref_block_popups{}, body_x, cy + sy,
                                body_w);
      cy += 30.0f;
      fOptJavascript.configure(
          sink, p, dark,
          state.engine_has_js
              ? (state.engine_jitless
                     ? "Enable JavaScript (hardened jitless V8 — no JIT/WASM)"
                     : "Enable JavaScript (live Chromium content setting)")
              : ("JavaScript engine excluded at compile time (" +
                 state.engine_id + ")"),
          state.engine_has_js
              ? (state.engine_jitless
                     ? ("Engine: " + state.engine_id + " | JS: " +
                        state.js_engine_name)
                     : "")
              : ("Engine: " + state.engine_id + " | JS: " +
                 state.js_engine_name + " | TLS: " + state.tls_backend_name),
          state.engine_has_js && state.prefs.javascript_enabled,
          toggle_pref_javascript{}, body_x, cy + sy, body_w);
      cy += (state.engine_has_js && !state.engine_jitless) ? 38.0f : 52.0f;
      place_divider();

      // Fingerprinting Protection (Cromite / RFP)
      place_h2(fPrivFpTitle);
      fPrivFpSub.setColour(p.text_muted);
      fPrivFpSub.apply({.anchor = scene::anchor::kTopLeft,
                        .x = body_x,
                        .y = cy + sy,
                        .maxWidth = body_w,
                        .visible = true});
      cy += 24.0f;
      fOptFpRfp.configure(
          sink, p, dark, "Enable Cromite / RFP anti-fingerprinting hardening",
          "Applies Blink readback noise and hardware masking switches to Chromium (restart required for active tabs).",
          state.prefs.fp_resist_fingerprinting, toggle_pref_fp_rfp{}, body_x,
          cy + sy, body_w);
      cy += 44.0f;
      if (state.prefs.fp_resist_fingerprinting) {
        fOptFpCanvas.configure(
            sink, p, dark,
            "Canvas 2D readback noise (defeats getImageData / toDataURL fingerprinting)",
            "", state.prefs.fp_canvas_noise, toggle_pref_fp_canvas{},
            body_x + 24.0f, cy + sy, body_w - 24.0f);
        cy += 28.0f;
        fOptFpWebgl.configure(
            sink, p, dark,
            "Mask WebGL UNMASKED_VENDOR / UNMASKED_RENDERER as Generic", "",
            state.prefs.fp_webgl_mask, toggle_pref_fp_webgl{}, body_x + 24.0f,
            cy + sy, body_w - 24.0f);
        cy += 28.0f;
        fOptFpAudio.configure(
            sink, p, dark,
            "AudioContext getChannelData / copyFromChannel noise injection", "",
            state.prefs.fp_audio_noise, toggle_pref_fp_audio{}, body_x + 24.0f,
            cy + sy, body_w - 24.0f);
        cy += 28.0f;
        fOptFpHardware.configure(
            sink, p, dark,
            "Cap navigator.hardwareConcurrency (4) and deviceMemory (8 GB)", "",
            state.prefs.fp_cap_hardware, toggle_pref_fp_hardware{},
            body_x + 24.0f, cy + sy, body_w - 24.0f);
        cy += 28.0f;
        fOptFpTimezone.configure(
            sink, p, dark,
            "Spoof timezone to UTC (TZ=UTC — takes effect on restart)", "",
            state.prefs.fp_spoof_timezone_utc, toggle_pref_fp_timezone{},
            body_x + 24.0f, cy + sy, body_w - 24.0f);
        cy += 36.0f;
      }
      place_divider();

      // Security — HTTPS-Only Mode
      place_h2(fPrivHttpsTitle);
      fPrivHttpsSub.setColour(p.text_muted);
      fPrivHttpsSub.apply({.anchor = scene::anchor::kTopLeft,
                           .x = body_x,
                           .y = cy + sy,
                           .maxWidth = body_w,
                           .visible = true});
      cy += 24.0f;
      fRadHttpsAll.configure(
          sink, p, dark, "Enable HTTPS-Only Mode in all windows",
          "Automatically upgrade http:// connections to https:// (preserves localhost).",
          state.prefs.https_only, set_https_only{true}, body_x, cy + sy, body_w);
      cy += 44.0f;
      fRadHttpsOff.configure(sink, p, dark, "Don't enable HTTPS-Only Mode", "",
                             !state.prefs.https_only, set_https_only{false},
                             body_x, cy + sy, body_w);
      cy += 38.0f;
      place_divider();

      // Certificates — Profile-Local NSS Isolation (Firefox parity)
      place_h2(fPrivCertTitle);
      fPrivCertSub.setColour(p.text_muted);
      fPrivCertSub.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = cy + sy,
                          .maxWidth = body_w,
                          .visible = true});
      cy += 24.0f;
      fOptIsolateNss.configure(
          sink, p, dark,
          "Isolate NSS certificate database inside profile (never touch host ~/.pki/nssdb)",
          "Active path: " + state.nss_db_path, state.prefs.isolate_nss_certdb,
          toggle_pref_isolate_nss{}, body_x, cy + sy, body_w);
      cy += 48.0f;
      place_ff_btn(fViewCertsBtn, "View Certificates...",
                   open_prefs_dialog{prefs_dialog::certificates}, body_x, cy,
                   152.0f, 30.0f);
      cy += 42.0f;
      place_divider();

      // DNS over HTTPS (Authentic Firefox Privacy & Security location!)
      place_h2(fPrivDohTitle);
      fPrivDohSub.setColour(p.text_muted);
      fPrivDohSub.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy + sy,
                         .maxWidth = body_w,
                         .visible = true});
      cy += 24.0f;
      const std::string doh_status =
          state.prefs.doh_mode == 0
              ? "Status: Off  (Using system DNS resolver)"
              : (state.prefs.doh_mode == 1
                     ? "Status: Active  —  Default Protection (Automatic)"
                     : ("Status: Active  —  " +
                        std::string(doh_mode_name(state.prefs.doh_mode)) +
                        "  (" +
                        std::string(doh_provider_name(state.prefs.doh_provider)) +
                        ")"));
      fDohStatusCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = cy + sy,
           .width = body_w,
           .height = 36.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 6.0f,
           .background = p.viewport_card_bg,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fDohStatusText.setText(doh_status);
      fDohStatusText.setColour(state.prefs.doh_mode == 0 ? p.text_muted
                                                         : p.accent);
      fDohStatusText.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x + 14.0f,
                            .y = cy + 10.0f + sy,
                            .maxWidth = body_w - 28.0f,
                            .visible = true});
      cy += 46.0f;

      fRadDohDefault.configure(
          sink, p, dark, "Default Protection",
          "Progressive Browser decides when to use secure DNS to protect your privacy.",
          state.prefs.doh_mode == 1, set_doh_mode{1}, body_x, cy + sy, body_w);
      cy += 44.0f;
      fRadDohIncreased.configure(
          sink, p, dark, "Increased Protection",
          "You choose your DNS provider. Falls back to system DNS if unavailable.",
          state.prefs.doh_mode == 2, set_doh_mode{2}, body_x, cy + sy, body_w);
      cy += 44.0f;
      fRadDohMax.configure(
          sink, p, dark, "Max Protection",
          "Always use encrypted DNS over HTTPS; never fall back to unencrypted DNS.",
          state.prefs.doh_mode == 3, set_doh_mode{3}, body_x, cy + sy, body_w);
      cy += 44.0f;
      if (state.prefs.doh_mode == 2 || state.prefs.doh_mode == 3) {
        fDohProvLbl.setColour(p.text_dim);
        fDohProvLbl.apply({.anchor = scene::anchor::kTopLeft,
                           .x = body_x + 28.0f,
                           .y = cy + 7.0f + sy,
                           .visible = true});
        fDohProviderDrop.configure(
            sink, p, std::string(doh_provider_name(state.prefs.doh_provider)),
            cycle_doh_provider{}, body_x + 152.0f, cy + sy, 230.0f, 30.0f);
        cy += 42.0f;
      }
      fRadDohOff.configure(sink, p, dark, "Off",
                           "Use your default DNS resolver.",
                           state.prefs.doh_mode == 0, set_doh_mode{0}, body_x,
                           cy + sy, body_w);
      content_bottom = cy + 64.0f;
    }

    // ---- 7. CONTAINERS ----
    if (is_containers) {
      place_ff_btn(fBackToGeneralBtn, "<  Back to General",
                   set_prefs_section{"general"}, body_x, cy, 148.0f, 28.0f);
      cy += 40.0f;
      fContainersInfoText.setText(
          state.privacy_feedback.empty()
              ? "Each container runs a separate Chromium cef_request_context_t with isolated cookies, cache, and storage."
              : state.privacy_feedback);
      fContainersInfoText.setColour(
          state.privacy_feedback.empty() ? p.text_muted : p.accent);
      fContainersInfoText.apply({.anchor = scene::anchor::kTopLeft,
                                 .x = body_x,
                                 .y = cy + sy,
                                 .maxWidth = body_w,
                                 .visible = true});
      cy += 28.0f;
      static constexpr std::array<tab_container, 4> kContainers{{
          tab_container::personal,
          tab_container::work,
          tab_container::banking,
          tab_container::shopping,
      }};
      for (std::size_t i = 0; i < kContainers.size(); ++i) {
        int cnt = 0;
        for (const tab &t : state.tabs)
          if (t.container == kContainers[i]) ++cnt;
        fContainerCards[i].configure(sink, p, m, kContainers[i], cnt,
                                     state.ephemeral_mode ||
                                         !state.engine_persistent,
                                     state.profile_dir, body_x, cy + sy, body_w,
                                     62.0f);
        cy += 72.0f;
      }
      content_bottom = cy + 24.0f;
    }

    // ---- 8. about:config (Searchable live typed preferences) ----
    if (is_config) {
      fSubheading.setText(
          "137 typed Progressive Browser preferences — live-applied to UI & engine and saved to prefs.json.");
      fSubheading.setColour(p.text_muted);
      fSubheading.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy - 4.0f + sy,
                         .maxWidth = body_w,
                         .visible = true});
      cy += 24.0f;

      const float sb_h = 34.0f;
      const float sb_y = cy + sy;
      const float sb_cy = sb_y + sb_h * 0.5f;
      fConfigSearchBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = sb_y,
           .width = body_w,
           .height = sb_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 4.0f,
           .background = ff_input_bg(dark),
           .border = scene::Border{.colour = ff_input_border(dark),
                                   .width = 1.0f},
           .visible = true});
      fConfigSearchIcon.setColour(p.icon_dim);
      fConfigSearchIcon.apply({.anchor = scene::anchor::kTopLeft,
                               .origin = scene::anchor::kCentre,
                               .x = body_x + 16.0f,
                               .y = sb_cy,
                               .width = 14.0f,
                               .height = 14.0f,
                               .relativeSize = scene::axes::kNone,
                               .visible = true});
      widgets::Theme cfg_theme{};
      style_input(cfg_theme);
      fConfigSearchInput.setTheme(cfg_theme);
      fConfigSearchInput.setFontSize(13.0f);
      fConfigSearchInput.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 28.0f,
                                .y = textarea_top_for_center(sb_cy, 13.0f),
                                .width = body_w - 40.0f,
                                .relativeSize = scene::axes::kNone,
                                .background = 0u,
                                .visible = true});
      cy += 44.0f;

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
      const auto btxt = [](bool b) { return b ? "true" : "false"; };
      const std::array<row_def, 137> defs{{
          {"browser.ui.era", std::string(era_key(state.era)), "Cycle", set_era{next_era(state.era)}},
          {"browser.ui.color_scheme", std::string(scheme_key(state.scheme)), "Toggle", toggle_scheme{}},
          {"browser.ui.density", std::string(density_key(state.density)), "Cycle", set_density{next_density(state.density)}},
          {"sidebar.verticalTabs", btxt(state.vertical_tabs), "Toggle", toggle_vertical_tabs{}},
          {"browser.toolbars.bookmarks.visibility", btxt(state.show_bookmarks_bar), "Toggle", toggle_bookmarks_bar{}},
          {"browser.startup.page.restore_session", btxt(state.prefs.restore_session), "Toggle", toggle_pref_restore_session{}},
          {"browser.link.open_newwindow", btxt(state.prefs.open_links_in_tabs), "Toggle", toggle_pref_open_links_in_tabs{}},
          {"browser.tabs.loadInBackground.switch", btxt(state.prefs.switch_to_new_tabs), "Toggle", toggle_pref_switch_to_new_tabs{}},
          {"browser.tabs.warnOnClose", btxt(state.prefs.confirm_close_multiple_tabs), "Toggle", toggle_pref_confirm_close_tabs{}},
          {"privacy.userContext.enabled", btxt(state.prefs.enable_container_tabs), "Toggle", toggle_pref_container_tabs{}},
          {"font.default.standard", state.prefs.default_font_family, "Cycle", cycle_default_font_family{}},
          {"font.size.variable", std::to_string(state.prefs.default_font_size), "Cycle", cycle_default_font_size{}},
          {"font.name.monospace", state.prefs.font_monospace, "Cycle", cycle_font_monospace{}},
          {"font.minimum-size", state.prefs.font_min_size == 0 ? "None" : std::to_string(state.prefs.font_min_size), "Cycle", cycle_font_min_size{}},
          {"browser.zoom.default_percent", std::to_string(state.prefs.default_zoom_percent), "+10%", set_default_zoom{+10}},
          {"browser.zoom.full.text_only", btxt(state.prefs.zoom_text_only), "Toggle", toggle_pref_zoom_text_only{}},
          {"intl.accept_languages", state.prefs.accept_languages, "Cycle", cycle_accept_languages{}},
          {"layout.spellcheckDefault", btxt(state.prefs.spellcheck_enabled), "Toggle", toggle_pref_spellcheck{}},
          {"browser.download.useDownloadDir", btxt(!state.prefs.downloads_always_ask), "Toggle", set_downloads_always_ask{!state.prefs.downloads_always_ask}},
          {"browser.download.dir", state.prefs.downloads_dir, "Reset", set_downloads_dir{"~/Downloads"}},
          {"browser.preferences.defaultPerformanceSettings.enabled", btxt(state.prefs.use_recommended_performance), "Toggle", toggle_pref_recommended_perf{}},
          {"layers.acceleration.disabled", btxt(!state.prefs.hardware_acceleration), "Toggle", toggle_pref_hw_accel{}},
          {"general.autoScroll", btxt(state.prefs.browsing_autoscroll), "Toggle", toggle_pref_autoscroll{}},
          {"general.smoothScroll", btxt(state.prefs.browsing_smooth_scroll), "Toggle", toggle_pref_smooth_scroll{}},
          {"accessibility.browsewithcaret", btxt(state.prefs.caret_browsing), "Toggle", toggle_pref_caret_browsing{}},
          {"accessibility.typeaheadfind", btxt(state.prefs.find_as_you_type), "Toggle", toggle_pref_find_as_you_type{}},
          {"network.proxy.type", std::string(proxy_mode_name(state.prefs.proxy_mode)), "Cycle", set_proxy_mode{(state.prefs.proxy_mode + 1) % 5}},
          {"network.proxy.http", state.prefs.proxy_http_host.empty() ? "(none)" : (state.prefs.proxy_http_host + ":" + std::to_string(state.prefs.proxy_http_port)), "Edit...", open_prefs_dialog{prefs_dialog::connection}},
          {"network.proxy.socks", state.prefs.proxy_socks_host.empty() ? "(none)" : (state.prefs.proxy_socks_host + ":" + std::to_string(state.prefs.proxy_socks_port)), "Edit...", open_prefs_dialog{prefs_dialog::connection}},
          {"network.proxy.autoconfig_url", state.prefs.proxy_pac_url.empty() ? "(none)" : state.prefs.proxy_pac_url, "Edit...", open_prefs_dialog{prefs_dialog::connection}},
          {"network.proxy.no_proxies_on", state.prefs.proxy_bypass_list.empty() ? "(none)" : state.prefs.proxy_bypass_list, "Edit...", open_prefs_dialog{prefs_dialog::connection}},
          {"network.proxy.socks_remote_dns", btxt(state.prefs.proxy_socks_remote_dns), "Edit...", open_prefs_dialog{prefs_dialog::connection}},
          {"network.trr.mode", std::string(doh_mode_name(state.prefs.doh_mode)), "Cycle", set_doh_mode{(state.prefs.doh_mode + 1) % 4}},
          {"network.trr.uri", std::string(doh_provider_name(state.prefs.doh_provider)), "Cycle", cycle_doh_provider{}},
          {"browser.startup.homepage", state.prefs.homepage_url, "Reset", set_homepage_url{"about:newtab"}},
          {"browser.newtabpage.enabled", btxt(state.prefs.newtab_use_home), "Toggle", toggle_pref_newtab_use_home{}},
          {"browser.search.defaultEngine", state.prefs.search_engine, "Cycle", cycle_search_engine{}},
          {"browser.search.widget.inNavBar", btxt(state.prefs.separate_search_bar), "Toggle", toggle_pref_separate_search_bar{}},
          {"browser.search.suggest.enabled", btxt(state.prefs.provide_search_suggestions), "Toggle", toggle_pref_search_suggestions{}},
          {"browser.urlbar.suggest.history", btxt(state.prefs.suggest_history), "Toggle", toggle_pref_suggest_history{}},
          {"browser.urlbar.suggest.bookmark", btxt(state.prefs.suggest_bookmarks), "Toggle", toggle_pref_suggest_bookmarks{}},
          {"browser.urlbar.suggest.openpage", btxt(state.prefs.suggest_open_tabs), "Toggle", toggle_pref_suggest_open_tabs{}},
          {"browser.contentblocking.category", std::string(tracking_level_name(state.prefs.tracking_protection)), "Cycle", set_tracking_protection{(state.prefs.tracking_protection % 3) + 1}},
          {"dom.security.https_only_mode", btxt(state.prefs.https_only), "Toggle", toggle_pref_https_only{}},
          {"privacy.globalprivacycontrol.enabled", btxt(state.prefs.send_gpc), "Toggle", toggle_pref_send_gpc{}},
          {"privacy.donottrackheader.enabled", btxt(state.prefs.send_dnt), "Toggle", toggle_pref_send_dnt{}},
          {"network.http.referer.XOriginPolicy", std::string(referer_policy_name(state.prefs.trim_referer)), "Cycle", set_referer_policy{(state.prefs.trim_referer + 1) % 3}},
          {"media.peerconnection.ice.no_host", btxt(state.prefs.webrtc_disable_non_proxied_udp), "Toggle", toggle_pref_webrtc_leak{}},
          {"security.primary_password.enabled", btxt(state.vault_present), state.vault_present ? "Change..." : "Set...", open_primary_password_dialog{state.vault_present ? 1 : 0}},
          {"security.nss.isolate_profile_certdb", btxt(state.prefs.isolate_nss_certdb), "Toggle", toggle_pref_isolate_nss{}},
          {"privacy.resistFingerprinting", btxt(state.prefs.fp_resist_fingerprinting), "Toggle", toggle_pref_fp_rfp{}},
          {"privacy.resistFingerprinting.canvas_noise", btxt(state.prefs.fp_canvas_noise), "Toggle", toggle_pref_fp_canvas{}},
          {"privacy.resistFingerprinting.webgl_mask", btxt(state.prefs.fp_webgl_mask), "Toggle", toggle_pref_fp_webgl{}},
          {"privacy.resistFingerprinting.audio_noise", btxt(state.prefs.fp_audio_noise), "Toggle", toggle_pref_fp_audio{}},
          {"privacy.resistFingerprinting.cap_hardware", btxt(state.prefs.fp_cap_hardware), "Toggle", toggle_pref_fp_hardware{}},
          {"privacy.resistFingerprinting.spoof_timezone_utc", btxt(state.prefs.fp_spoof_timezone_utc), "Toggle", toggle_pref_fp_timezone{}},
          {"privacy.resistFingerprinting.letterboxing", btxt(state.prefs.fp_letterboxing), "Toggle", toggle_pref_fp_letterboxing{}},
          {"permissions.image.block_all", btxt(state.prefs.image_block_all), "Toggle", toggle_pref_image_opt{0}},
          {"permissions.image.block_webp", btxt(state.prefs.image_block_webp), "Toggle", toggle_pref_image_opt{1}},
          {"permissions.image.block_avif", btxt(state.prefs.image_block_avif), "Toggle", toggle_pref_image_opt{2}},
          {"permissions.image.block_gif", btxt(state.prefs.image_block_gif), "Toggle", toggle_pref_image_opt{3}},
          {"permissions.image.block_svg", btxt(state.prefs.image_block_svg), "Toggle", toggle_pref_image_opt{4}},
          {"permissions.image.block_png", btxt(state.prefs.image_block_png), "Toggle", toggle_pref_image_opt{5}},
          {"permissions.image.block_jpeg", btxt(state.prefs.image_block_jpeg), "Toggle", toggle_pref_image_opt{6}},
          {"permissions.image.block_bmp_ico", btxt(state.prefs.image_block_bmp_ico), "Toggle", toggle_pref_image_opt{7}},
          {"permissions.image.strip_accept_header", btxt(state.prefs.image_filter_strip_accept), "Toggle", toggle_pref_image_opt{8}},
          {"permissions.image.blocked_extensions", state.prefs.image_blocked_extensions.empty() ? "(none)" : state.prefs.image_blocked_extensions, "Edit...", open_prefs_dialog{prefs_dialog::perm_images}},
          {"network.pb.block_local_network_access", btxt(state.prefs.block_local_network_access), "Toggle", toggle_pref_net_guard{0}},
          {"network.pb.block_speculation_prefetch", btxt(state.prefs.block_speculation_prefetch), "Toggle", toggle_pref_net_guard{1}},
          {"network.pb.harden_tls_hsts_altsvc", btxt(state.prefs.harden_tls_hsts_altsvc), "Toggle", toggle_pref_net_guard{2}},
          {"network.pb.proxy_fail_closed", btxt(state.prefs.proxy_fail_closed), "Toggle", toggle_pref_net_guard{3}},
          {"privacy.query_stripping.enabled", btxt(state.prefs.strip_tracking_params), "Toggle", toggle_pref_net_guard{4}},
          {"privacy.bounceTrackingProtection.enabled", btxt(state.prefs.block_bounce_tracking), "Toggle", toggle_pref_net_guard{5}},
          {"privacy.userContext.personal.proxy", state.prefs.container_proxy_personal.empty() ? "(inherit)" : state.prefs.container_proxy_personal, "Cycle", set_container_proxy{"personal", state.prefs.container_proxy_personal.empty() ? "socks5://127.0.0.1:9050" : (state.prefs.container_proxy_personal == "socks5://127.0.0.1:9050" ? "direct" : "")}},
          {"privacy.userContext.work.proxy", state.prefs.container_proxy_work.empty() ? "(inherit)" : state.prefs.container_proxy_work, "Cycle", set_container_proxy{"work", state.prefs.container_proxy_work.empty() ? "socks5://127.0.0.1:1080" : (state.prefs.container_proxy_work == "socks5://127.0.0.1:1080" ? "direct" : "")}},
          {"privacy.userContext.banking.proxy", state.prefs.container_proxy_banking.empty() ? "(inherit)" : state.prefs.container_proxy_banking, "Cycle", set_container_proxy{"banking", state.prefs.container_proxy_banking.empty() ? "direct" : ""}},
          {"privacy.userContext.shopping.proxy", state.prefs.container_proxy_shopping.empty() ? "(inherit)" : state.prefs.container_proxy_shopping, "Cycle", set_container_proxy{"shopping", state.prefs.container_proxy_shopping.empty() ? "socks5://127.0.0.1:9050" : (state.prefs.container_proxy_shopping == "socks5://127.0.0.1:9050" ? "direct" : "")}},
          {"privacy.ephemeral_engine_cache", btxt(state.prefs.ephemeral_engine_cache), "Toggle", toggle_pref_ephemeral_cache{}},
          {"privacy.sqlite.secure_delete", btxt(state.prefs.sqlite_secure_delete), "Toggle", toggle_pref_net_guard{6}},
          {"dom.serviceWorkers.enabled", btxt(!state.prefs.block_service_workers), "Toggle", toggle_pref_net_guard{7}},
          {"javascript.options.jit.default_disabled", btxt(state.prefs.jit_default_disabled), "Toggle", toggle_pref_net_guard{8}},
          {"webgl.default_disabled", btxt(state.prefs.webgl_default_disabled), "Toggle", toggle_pref_net_guard{9}},
          {"network.pb.matrix_firewall.enabled", btxt(state.prefs.matrix_firewall_enabled), "Toggle", toggle_pref_net_guard{10}},
          {"network.pb.matrix_firewall.block_3p_script", btxt((state.prefs.matrix_block_mask & (1u << 0)) != 0u), "Toggle", toggle_pref_net_guard{11}},
          {"network.pb.matrix_firewall.block_3p_frame", btxt((state.prefs.matrix_block_mask & (1u << 1)) != 0u), "Toggle", toggle_pref_net_guard{12}},
          {"network.pb.matrix_firewall.block_3p_xhr", btxt((state.prefs.matrix_block_mask & (1u << 2)) != 0u), "Toggle", toggle_pref_net_guard{13}},
          {"network.pb.matrix_firewall.block_3p_font", btxt((state.prefs.matrix_block_mask & (1u << 4)) != 0u), "Toggle", toggle_pref_net_guard{14}},
          {"browser.tabs.freeze_background", btxt(state.prefs.freeze_background_tabs), "Toggle", toggle_pref_net_guard{15}},
          {"network.pb.block_compression_dict", btxt(state.prefs.block_compression_dict), "Toggle", toggle_pref_net_guard{16}},
          {"network.pb.strip_auth_on_redirect", btxt(state.prefs.strip_auth_on_redirect), "Toggle", toggle_pref_net_guard{17}},
          {"security.csp.block_reports", btxt(state.prefs.block_csp_reports), "Toggle", toggle_pref_net_guard{18}},
          {"dom.origin_trials.block", btxt(state.prefs.block_origin_trials), "Toggle", toggle_pref_net_guard{19}},
          {"network.pb.block_external_protocols", btxt(state.prefs.block_external_protocols), "Toggle", toggle_pref_net_guard{20}},
          {"security.mixed_content.block_display_content", btxt(state.prefs.block_mixed_content), "Toggle", toggle_pref_net_guard{21}},
          {"network.pb.offline_mode", btxt(state.prefs.offline_mode), "Toggle", toggle_pref_net_guard{22}},
          {"privacy.container_auto_purge_on_close", btxt(state.prefs.container_auto_purge), "Toggle", toggle_pref_net_guard{23}},
          {"network.pb.force_nosniff", btxt(state.prefs.force_nosniff), "Toggle", toggle_pref_net_guard{24}},
          {"media.peerconnection.enabled", btxt(!state.prefs.webrtc_hard_disable), "Toggle", toggle_pref_net_guard{25}},
          {"network.dns.disableIPv6", btxt(state.prefs.disable_ipv6), "Toggle", toggle_pref_net_guard{26}},
          {"network.pb.block_dns_rebinding", btxt(state.prefs.block_dns_rebinding), "Toggle", toggle_pref_net_guard{27}},
          {"dom.storage_access.block", btxt(state.prefs.block_storage_access_api), "Toggle", toggle_pref_net_guard{28}},
          {"dom.events.asyncClipboard.block_read", btxt(state.prefs.block_clipboard_read), "Toggle", toggle_pref_net_guard{29}},
          {"network.pb.strip_3p_etag", btxt(state.prefs.strip_3p_etag), "Toggle", toggle_pref_net_guard{30}},
          {"network.pb.enforce_coop_same_origin", btxt(state.prefs.enforce_coop_same_origin), "Toggle", toggle_pref_net_guard{31}},
          {"network.pb.block_url_credentials", btxt(state.prefs.block_url_credentials), "Toggle", toggle_pref_net_guard{32}},
          {"security.tls.version.min_1_3", btxt(state.prefs.tls_min_1_3), "Toggle", toggle_pref_net_guard{33}},
          {"network.cookie.max_days", state.prefs.cookie_max_days == 0 ? "session" : (std::to_string(state.prefs.cookie_max_days) + "d"), "Cycle", toggle_pref_net_guard{34}},
          {"javascript.options.shared_memory.block", btxt(state.prefs.disable_shared_array_buffer), "Toggle", toggle_pref_net_guard{35}},
          {"javascript.options.wasm_simd_gc.block", btxt(state.prefs.disable_wasm_simd_gc), "Toggle", toggle_pref_net_guard{36}},
          {"media.preload.block_auto", btxt(state.prefs.disable_media_preload), "Toggle", toggle_pref_net_guard{37}},
          {"security.mixed_content.block_forms", btxt(state.prefs.block_mixed_forms), "Toggle", toggle_pref_net_guard{38}},
          {"privacy.window.mask_os_title", btxt(state.prefs.mask_os_window_title), "Toggle", toggle_pref_net_guard{39}},
          {"javascript.options.v8_max_heap_mb", state.prefs.v8_max_heap_mb == 0 ? "unbounded" : (std::to_string(state.prefs.v8_max_heap_mb) + " MiB"), "Cycle", toggle_pref_net_guard{40}},
          {"network.http.referer.disallowCrossSiteRelaxingDefault", btxt(state.prefs.disallow_cross_site_referrer_relax), "Toggle", toggle_pref_net_guard{41}},
          {"javascript.options.disk_code_cache.disable", btxt(state.prefs.disable_disk_code_cache), "Toggle", toggle_pref_net_guard{42}},
          {"dom.quotaManager.cap_mb", state.prefs.storage_quota_cap_mb == 0 ? "unbounded" : (std::to_string(state.prefs.storage_quota_cap_mb) + " MiB"), "Cycle", toggle_pref_net_guard{43}},
          {"media.capture_stream.block", btxt(state.prefs.disable_media_capture_stream), "Toggle", toggle_pref_net_guard{44}},
          {"full-screen-api.pointer-lock.block", btxt(state.prefs.disable_pointer_lock), "Toggle", toggle_pref_net_guard{45}},
          {"dom.disable_beforeunload_and_back_hijack", btxt(state.prefs.block_back_hijack_beforeunload), "Toggle", toggle_pref_net_guard{46}},
          {"dom.event.clipboardevents.force_allow_paste", btxt(state.prefs.force_allow_paste), "Toggle", toggle_pref_net_guard{47}},
          {"dom.event.contextmenu.force_browser_menu", btxt(state.prefs.force_context_menu), "Toggle", toggle_pref_net_guard{48}},
          {"gfx.downloadable_fonts.mode", state.prefs.remote_fonts_mode == 0 ? "all" : (state.prefs.remote_fonts_mode == 1 ? "first-party" : "none"), "Cycle", toggle_pref_net_guard{49}},
          {"security.upgrade_insecure_requests.header", btxt(state.prefs.inject_upgrade_insecure_requests), "Toggle", toggle_pref_net_guard{50}},
          {"security.csp.inject_baseline", btxt(state.prefs.inject_baseline_csp), "Toggle", toggle_pref_net_guard{51}},
          {"network.preload.strip_link_header", btxt(state.prefs.strip_http_link_preload), "Toggle", toggle_pref_net_guard{52}},
          {"network.websocket.extensions.permessage_deflate.disable", btxt(state.prefs.disable_ws_deflate), "Toggle", toggle_pref_net_guard{53}},
          {"network.proxy.pac.strip_url_path", btxt(state.prefs.strip_pac_url_path), "Toggle", toggle_pref_net_guard{54}},
          {"network.manage-offline-status.spoof_online", btxt(state.prefs.spoof_navigator_online), "Toggle", toggle_pref_net_guard{55}},
          {"media.eme.disabled", btxt(state.prefs.disable_eme), "Toggle", toggle_pref_net_guard{56}},
          {"dom.cookieStore.disabled", btxt(state.prefs.disable_cookie_store), "Toggle", toggle_pref_net_guard{57}},
          {"dom.cross_tab_sync.block_locks_broadcast", btxt(state.prefs.disable_cross_tab_sync), "Toggle", toggle_pref_net_guard{58}},
          {"full-screen-api.disabled", btxt(state.prefs.disable_fullscreen_api), "Toggle", toggle_pref_net_guard{59}},
          {"media.videocontrols.picture-in-picture.disabled", btxt(state.prefs.disable_video_pip), "Toggle", toggle_pref_net_guard{60}},
          {"browser.android.toolbar_bottom", btxt(state.prefs.android_bottom_toolbar), "Toggle", toggle_pref_android_bottom_bar{}},
          {"privacy.librejs.mode", std::string(librejs_mode_name(state.prefs.librejs_mode)), "Cycle", cycle_librejs_mode{}},
          {"privacy.security.preset", std::string(security_preset_name(state.prefs.security_preset)), "Strict", apply_privacy_preset{1}},
          {"browser.reader.enabled", btxt(state.prefs.reader_mode), "Toggle", toggle_reader_mode{}},
      }};

      const std::string q = fConfigSearchInput.plainText();
      std::size_t shown = 0;
      for (std::size_t i = 0; i < defs.size() && shown < fConfigRows.size();
           ++i) {
        if (!q.empty() && !contains_ci(defs[i].key, q) &&
            !contains_ci(defs[i].val, q))
          continue;
        fConfigRows[shown].configure(
            sink, p, m, defs[i].key, defs[i].val, defs[i].btn, defs[i].act,
            (shown % 2) == 0, body_x,
            cy + 22.0f + static_cast<float>(shown) * 38.0f + sy, body_w, 36.0f);
        ++shown;
      }
      fConfigCountText.setText("Showing " + std::to_string(shown) + " of " +
                               std::to_string(defs.size()) +
                               " preferences (scroll with mouse wheel)");
      fConfigCountText.setColour(p.text_muted);
      fConfigCountText.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x + 4.0f,
                              .y = cy + sy,
                              .visible = true});
      content_bottom = cy + 28.0f + static_cast<float>(shown) * 38.0f + 24.0f;
    }

    // ---- 9. about:addons (Firefox Add-ons Manager & PB-GeckoExt) ----
    if (is_addons) {
      fSubheading.setText(
          state.engine_has_extensions
              ? "Load real Firefox .xpi WebExtensions (Manifest V2 & V3) via the native PB-GeckoExt browser.* translation layer."
              : ("Modular Zero-JS build (" + state.engine_id +
                 ") — WebExtensions require a JS runtime and are excluded at compile time."));
      fSubheading.setColour(p.text_muted);
      fSubheading.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = cy - 4.0f + sy,
                         .maxWidth = body_w,
                         .visible = true});
      cy += 26.0f;

      const float card_h = state.ext_status_msg.empty() ? 94.0f : 118.0f;
      fAddonInstallCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = cy + sy,
           .width = body_w,
           .height = card_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 8.0f,
           .background = p.viewport_card_bg,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fAddonInstallTitle.setColour(p.text);
      fAddonInstallTitle.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 16.0f,
                                .y = cy + 14.0f + sy,
                                .maxWidth = body_w - 32.0f,
                                .visible = true});
      const float btn_w = 148.0f;
      const float inp_w = std::max(140.0f, body_w - 32.0f - btn_w - 10.0f);
      const float row_y = cy + 44.0f;
      fAddonPathBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x + 16.0f,
           .y = row_y + sy,
           .width = inp_w,
           .height = 32.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 4.0f,
           .background = ff_input_bg(dark),
           .border = scene::Border{.colour = ff_input_border(dark),
                                   .width = 1.0f},
           .visible = true});
      widgets::Theme ath{};
      style_input(ath);
      fAddonPathInput.setTheme(ath);
      fAddonPathInput.setFontSize(12.5f);
      fAddonPathInput.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x + 20.0f,
                             .y = textarea_top_for_center(row_y + 16.0f + sy,
                                                          12.5f),
                             .width = inp_w - 8.0f,
                             .relativeSize = scene::axes::kNone,
                             .background = 0u,
                             .visible = true});
      fAddonInstallBtn.configure(
          [this, sink]() {
            if (sink)
              sink->ask(install_extension{fAddonPathInput.plainText()});
          },
          "Install .xpi / Folder", 12.5f, body_x + 16.0f + inp_w + 10.0f,
          row_y + sy, btn_w, 32.0f, 4.0f, p.accent, p.accent,
          ff_primary_fg(dark), std::nullopt, true);
      if (!state.ext_status_msg.empty()) {
        const bool is_err =
            state.ext_status_msg.find("failed") != std::string::npos ||
            state.ext_status_msg.find("Failed") != std::string::npos;
        fAddonStatusText.setText(state.ext_status_msg);
        fAddonStatusText.setColour(is_err ? 0xFFFF6B6Bu : p.accent);
        fAddonStatusText.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 16.0f,
                                .y = cy + 86.0f + sy,
                                .maxWidth = body_w - 32.0f,
                                .visible = true});
      }
      cy += card_h + 22.0f;

      fAddonListTitle.setText(
          "Installed Extensions (" + std::to_string(state.extensions.size()) +
          ")");
      fAddonListTitle.setColour(p.text);
      fAddonListTitle.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x,
                             .y = cy + sy,
                             .visible = true});
      cy += 30.0f;

      if (state.extensions.empty()) {
        fAddonEmptyCard.apply(
            {.anchor = scene::anchor::kTopLeft,
             .x = body_x,
             .y = cy + sy,
             .width = body_w,
             .height = 76.0f,
             .relativeSize = scene::axes::kNone,
             .cornerRadius = 8.0f,
             .background = p.viewport_card_bg,
             .border = scene::Border{.colour = p.viewport_card_border,
                                     .width = 1.0f},
             .visible = true});
        fAddonEmptyTitle.setText(
            state.engine_has_extensions
                ? "No Firefox extensions installed yet"
                : "Zero-JS Modular Build — Extensions Disabled");
        fAddonEmptyTitle.setColour(p.text);
        fAddonEmptyTitle.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 16.0f,
                                .y = cy + 16.0f + sy,
                                .visible = true});
        fAddonEmptyHint.setText(
            state.engine_has_extensions
                ? "Install any Firefox .xpi package or unpacked folder above, or launch with --install-extension=/path/to/addon.xpi."
                : ("Active engine: " + state.engine_id + " | JS: " +
                   state.js_engine_name + " | TLS: " + state.tls_backend_name +
                   ". Rebuild with -DPB_ENGINE=cef -DPB_ENABLE_EXTENSIONS=ON to enable WebExtensions."));
        fAddonEmptyHint.setColour(p.text_muted);
        fAddonEmptyHint.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 16.0f,
                               .y = cy + 42.0f + sy,
                               .maxWidth = body_w - 32.0f,
                               .visible = true});
        cy += 92.0f;
      } else {
        const std::size_t n =
            std::min<std::size_t>(state.extensions.size(), fAddonCards.size());
        for (std::size_t i = 0; i < n; ++i) {
          skia::Sp<skia::SkImage> ic;
          if (ext_icons) {
            if (auto it = ext_icons->find(state.extensions[i].uuid);
                it != ext_icons->end())
              ic = it->second.image;
          }
          fAddonCards[i].configure(sink, p, dark, state.extensions[i],
                                   std::move(ic), body_x, cy + sy, body_w);
          cy += 124.0f;
        }
      }

      cy += 8.0f;
      fAddonCompatCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = body_x,
           .y = cy + sy,
           .width = body_w,
           .height = 92.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 8.0f,
           .background = p.viewport_card_bg,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fAddonCompatTitle.setText(
          state.engine_has_extensions
              ? "PB-GeckoExt — Firefox WebExtension Translation Layer (MV2 + MV3)"
              : ("Modular Engine Capabilities — " + state.engine_id));
      fAddonCompatTitle.setColour(p.accent);
      fAddonCompatTitle.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 16.0f,
                               .y = cy + 14.0f + sy,
                               .maxWidth = body_w - 32.0f,
                               .visible = true});
      fAddonCompatBody1.setText(
          state.engine_has_extensions
              ? "Active: moz-extension://, V8 BG hosts (MV2/MV3/importScripts), static+dynamic CS, blocking webRequest + Gecko filterResponseData, DNR, PNG icons."
              : ("Engine: " + state.engine_id + " | JS Runtime: " +
                 state.js_engine_name + " | TLS: " + state.tls_backend_name +
                 (state.is_android ? " | Target: Android NativeActivity"
                                   : " | Target: Desktop")));
      fAddonCompatBody1.setColour(p.text_dim);
      fAddonCompatBody1.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 16.0f,
                               .y = cy + 40.0f + sy,
                               .maxWidth = body_w - 32.0f,
                               .visible = true});
      fAddonCompatBody2.setText(
          state.engine_has_extensions
              ? "Translated browser.* / chrome.* APIs: runtime+Port, storage, tabs, scripting, contentScripts, cookies (per-container), native menus, bookmarks, history, privacy."
              : "Zero-JS attack surface: HTML5 <script> tags stripped, <noscript> rendered, shared ETP & 3-layer image filter active, per-container cookie jars.");
      fAddonCompatBody2.setColour(p.text_muted);
      fAddonCompatBody2.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 16.0f,
                               .y = cy + 62.0f + sy,
                               .maxWidth = body_w - 32.0f,
                               .visible = true});
      content_bottom = cy + 124.0f;
    }

    // ---- 10. about:privacy (FOSS Privacy & Anti-Fingerprinting Dashboard) ----
    if (is_privacy_dash) {
      fHeading.apply({.visible = false});
      float py = 24.0f;
      fPrivDashTitle.setColour(p.text);
      fPrivDashTitle.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x,
                            .y = py + sy,
                            .maxWidth = body_w,
                            .visible = true});
      py += 30.0f;
      fPrivDashSub.setColour(p.text_muted);
      fPrivDashSub.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = py + sy,
                          .maxWidth = body_w,
                          .visible = true});
      py += 30.0f;

      int tot_tr = 0, tot_im = 0, tot_pp = 0, tot_hu = 0, tot_loc = 0,
          tot_str = 0, tot_lf = 0, tot_lb = 0;
      for (const auto &t : state.tabs) {
        tot_tr += t.blocked_trackers;
        tot_im += t.blocked_images;
        tot_pp += t.blocked_popups;
        tot_hu += t.https_upgrades;
        tot_loc += t.blocked_local_requests;
        tot_str += t.stripped_tracking_params;
        tot_lf += t.librejs_free_scripts;
        tot_lb += t.librejs_blocked_scripts;
      }
      fPrivDashStatsCard.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x,
                                .y = py + sy,
                                .width = body_w,
                                .height = 152.0f,
                                .relativeSize = scene::axes::kNone,
                                .cornerRadius = 8.0f,
                                .background = p.viewport_card_bg,
                                .border = scene::Border{.colour = p.viewport_card_border,
                                                        .width = 1.0f},
                                .visible = true});
      fPrivDashStats1.setText(
          "Session Totals — Trackers: " + std::to_string(tot_tr) +
          "  |  Images: " + std::to_string(tot_im) +
          "  |  Popups: " + std::to_string(tot_pp) +
          "  |  HTTPS Upgrades: " + std::to_string(tot_hu));
      fPrivDashStats1.setColour(p.privacy_safe);
      fPrivDashStats1.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x + 16.0f,
                             .y = py + 14.0f + sy,
                             .maxWidth = body_w - 32.0f,
                             .visible = true});
      fPrivDashStats2.setText(
          "Local-Net Blocks: " + std::to_string(tot_loc) +
          "  |  Stripped Link Params: " + std::to_string(tot_str) +
          "  |  Engine: " + state.engine_id +
          "  |  Preset: " + std::string(security_preset_name(state.prefs.security_preset)));
      fPrivDashStats2.setColour(p.text_dim);
      fPrivDashStats2.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x + 16.0f,
                             .y = py + 42.0f + sy,
                             .maxWidth = body_w - 32.0f,
                             .visible = true});
      fPrivDashLibreJs.setText(
          "GNU LibreJS Mode: " +
          std::string(librejs_mode_name(state.prefs.librejs_mode)) +
          "  |  Free JS verified: " + std::to_string(tot_lf) +
          "  |  Non-free flagged/blocked: " + std::to_string(tot_lb));
      fPrivDashLibreJs.setColour(state.prefs.librejs_mode == 2 ? p.privacy_onion
                                                               : p.text_dim);
      fPrivDashLibreJs.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x + 16.0f,
                              .y = py + 68.0f + sy,
                              .maxWidth = body_w - 32.0f,
                              .visible = true});
      const auto audit = compute_privacy_audit(state);
      fPrivDashAudit.setText(
          "Live Privacy Hardening Grade: " + audit.grade + " (" +
          std::to_string(audit.score) + "% — " + std::to_string(audit.passed) +
          "/" + std::to_string(audit.total) + " defenses active)" +
          (state.vault_unlocked ? "  |  AEAD Vault: Encrypted at Rest" : ""));
      fPrivDashAudit.setColour(audit.score >= 82
                                   ? p.privacy_safe
                                   : (audit.score >= 65 ? p.privacy_warn
                                                        : p.privacy_danger));
      fPrivDashAudit.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x + 16.0f,
                            .y = py + 96.0f + sy,
                            .maxWidth = body_w - 32.0f,
                            .visible = true});
      fPrivDashAuditHint.setText(audit.missing_hint);
      fPrivDashAuditHint.setColour(p.text_muted);
      fPrivDashAuditHint.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x + 16.0f,
                                .y = py + 122.0f + sy,
                                .maxWidth = body_w - 32.0f,
                                .visible = true});
      py += 170.0f;

      fPrivDashPresetLbl.setColour(p.text);
      fPrivDashPresetLbl.apply({.anchor = scene::anchor::kTopLeft,
                                .x = body_x,
                                .y = py + sy,
                                .maxWidth = body_w,
                                .visible = true});
      py += 26.0f;
      const float pw_btn = std::min(168.0f, std::max(112.0f, (body_w - 24.0f) * 0.25f));
      auto cfg_preset = [&](text_pill_button &btn, int idx, const char *lbl, float bx) {
        const bool sel = (state.prefs.security_preset == idx);
        btn.configure(sink, apply_privacy_preset{idx}, lbl, 12.0f, bx, py + sy,
                      pw_btn, 32.0f, 6.0f,
                      sel ? p.button_checked_bg : p.viewport_card_bg,
                      p.button_hover_bg, sel ? p.accent : p.text,
                      scene::Border{.colour = sel ? p.accent : p.viewport_card_border,
                                    .width = 1.0f},
                      true);
      };
      cfg_preset(fPrivPresetStd, 0, "Standard", body_x);
      cfg_preset(fPrivPresetStrict, 1, "Strict (LibreWolf)", body_x + pw_btn + 8.0f);
      cfg_preset(fPrivPresetMax, 2, "Maximum (Tor/Mullvad)", body_x + (pw_btn + 8.0f) * 2.0f);
      cfg_preset(fPrivPresetZeroJs, 3, "Paranoid Zero-JS", body_x + (pw_btn + 8.0f) * 3.0f);
      py += 50.0f;

      fPrivDashToolsLbl.setColour(p.text);
      fPrivDashToolsLbl.apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x,
                               .y = py + sy,
                               .maxWidth = body_w,
                               .visible = true});
      py += 26.0f;
      const float tw_btn = std::min(190.0f, std::max(120.0f, (body_w - 24.0f) * 0.25f));
      fPrivLibreJsBtn.configure(
          sink, cycle_librejs_mode{},
          "LibreJS: " + std::string(librejs_mode_name(state.prefs.librejs_mode)),
          12.0f, body_x, py + sy, tw_btn, 32.0f, 6.0f, p.viewport_card_bg,
          p.button_hover_bg, p.privacy_onion,
          scene::Border{.colour = p.privacy_onion, .width = 1.0f}, true);
      fPrivNewIdBtn.configure(
          sink, new_identity{}, "New Identity (Burn)", 12.0f,
          body_x + tw_btn + 8.0f, py + sy, tw_btn, 32.0f, 6.0f,
          p.viewport_card_bg, p.close_hover_bg, p.privacy_danger,
          scene::Border{.colour = p.privacy_danger, .width = 1.0f}, true);
      fPrivExportBtn.configure(
          sink, export_policy_json{}, "Export pb_policy.json", 12.0f,
          body_x + (tw_btn + 8.0f) * 2.0f, py + sy, tw_btn, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.text,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      fPrivImportBtn.configure(
          sink, import_policy_json{}, "Import pb_policy.json", 12.0f,
          body_x + (tw_btn + 8.0f) * 3.0f, py + sy, tw_btn, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.text,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      py += 40.0f;
      const bool tor_on =
          (state.prefs.proxy_mode == 3 &&
           state.prefs.proxy_socks_host == "127.0.0.1" &&
           state.prefs.proxy_socks_port == 9050);
      fPrivTorBtn.configure(
          sink, toggle_tor_proxy{},
          tor_on ? "Tor SOCKS5h: ON (9050)" : "Tor SOCKS5h: OFF", 12.0f,
          body_x, py + sy, tw_btn, 32.0f, 6.0f,
          tor_on ? p.button_checked_bg : p.viewport_card_bg, p.button_hover_bg,
          p.privacy_onion,
          scene::Border{.colour = p.privacy_onion, .width = 1.0f}, true);
      fPrivExpBmBtn.configure(
          sink, export_bookmarks_html{}, "Export bookmarks.html", 12.0f,
          body_x + tw_btn + 8.0f, py + sy, tw_btn, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.text,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      fPrivImpBmBtn.configure(
          sink, import_bookmarks_html{}, "Import bookmarks.html", 12.0f,
          body_x + (tw_btn + 8.0f) * 2.0f, py + sy, tw_btn, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.text,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      py += 40.0f;
      fPrivExpBackupBtn.configure(
          sink, export_encrypted_backup{}, "Export E2EE Backup (.pbenc)", 12.0f,
          body_x, py + sy, tw_btn + 44.0f, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.privacy_safe,
          scene::Border{.colour = p.privacy_safe, .width = 1.0f}, true);
      fPrivImpBackupBtn.configure(
          sink, import_encrypted_backup{}, "Restore E2EE Backup (.pbenc)", 12.0f,
          body_x + tw_btn + 52.0f, py + sy, tw_btn + 44.0f, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.accent,
          scene::Border{.colour = p.accent, .width = 1.0f}, true);
      py += 46.0f;
      fPrivFiltersLbl.setColour(p.text);
      fPrivFiltersLbl.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x,
                             .y = py + sy,
                             .maxWidth = body_w,
                             .visible = true});
      py += 24.0f;
      fPrivFiltersInfo.setText(
          "Active custom ABP/uBO/hosts rules: " +
          std::to_string(state.loaded_filter_rules) +
          "  (+ 368 built-in FNV-1a tracker domains)  |  Drop *.txt lists into " +
          (state.profile_dir.empty() ? "<profile>/filters/"
                                     : (state.profile_dir + "/filters/")));
      fPrivFiltersInfo.setColour(p.text_dim);
      fPrivFiltersInfo.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x,
                              .y = py + sy,
                              .maxWidth = body_w,
                              .visible = true});
      py += 26.0f;
      fPrivReloadFiltersBtn.configure(
          sink, reload_filter_lists{}, "Reload Filter Lists (*.txt)", 12.0f,
          body_x, py + sy, 210.0f, 32.0f, 6.0f, p.viewport_card_bg,
          p.button_hover_bg, p.accent,
          scene::Border{.colour = p.accent, .width = 1.0f}, true);
      py += 46.0f;
      fPrivLogLbl.setColour(p.text);
      fPrivLogLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x,
                         .y = py + sy,
                         .maxWidth = body_w - 110.0f,
                         .visible = true});
      fPrivLogClearBtn.configure(
          sink, clear_audit_log{}, "Clear Log", 11.5f,
          body_x + std::max(260.0f, body_w - 96.0f), py - 4.0f + sy, 92.0f,
          26.0f, 6.0f, p.viewport_card_bg, p.button_hover_bg, p.text_dim,
          scene::Border{.colour = p.viewport_card_border, .width = 1.0f}, true);
      py += 28.0f;
      const std::size_t log_n =
          std::min<std::size_t>(state.recent_blocks.size(), fPrivLogRows.size());
      const float log_card_h =
          log_n == 0 ? 44.0f : (20.0f + static_cast<float>(log_n) * 20.0f);
      fPrivLogCard.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = py + sy,
                          .width = body_w,
                          .height = log_card_h,
                          .relativeSize = scene::axes::kNone,
                          .cornerRadius = 8.0f,
                          .background = p.viewport_card_bg,
                          .border = scene::Border{.colour = p.viewport_card_border,
                                                  .width = 1.0f},
                          .visible = true});
      if (log_n == 0) {
        fPrivLogRows[0].setText(
            "No blocked requests recorded yet — shield interceptions appear here live without DevTools.");
        fPrivLogRows[0].setColour(p.text_muted);
        fPrivLogRows[0].apply({.anchor = scene::anchor::kTopLeft,
                               .x = body_x + 14.0f,
                               .y = py + 14.0f + sy,
                               .maxWidth = body_w - 28.0f,
                               .visible = true});
      } else {
        for (std::size_t li = 0; li < log_n; ++li) {
          const auto &ev = state.recent_blocks[li];
          fPrivLogRows[li].setText("#" + std::to_string(ev.seq) + "  [" +
                                   ev.reason + "]  " + ev.host);
          const bool is_crit =
              (ev.reason == "tofu-mismatch" || ev.reason == "localhost-lna" ||
               ev.reason == "dns-rebinding" || ev.reason == "mixed-form");
          fPrivLogRows[li].setColour(is_crit ? p.privacy_danger
                                             : (ev.reason.rfind("librejs", 0) == 0
                                                    ? p.privacy_onion
                                                    : p.text_dim));
          fPrivLogRows[li].apply(
              {.anchor = scene::anchor::kTopLeft,
               .x = body_x + 14.0f,
               .y = py + 10.0f + static_cast<float>(li) * 20.0f + sy,
               .maxWidth = body_w - 28.0f,
               .visible = true});
        }
      }
      py += log_card_h + 14.0f;
      if (!state.policy_feedback.empty()) {
        fPrivDashFeedback.setText(state.policy_feedback);
        fPrivDashFeedback.setColour(p.privacy_safe);
        fPrivDashFeedback.apply({.anchor = scene::anchor::kTopLeft,
                                 .x = body_x,
                                 .y = py + sy,
                                 .maxWidth = body_w,
                                 .visible = true});
        py += 26.0f;
      }
      content_bottom = py + 32.0f;
    }

    // ---- 11. about:certificate (Live TLS Certificate & Security Inspector) ----
    if (is_cert_view) {
      fHeading.apply({.visible = false});
      float py = 24.0f;
      const tab *inspected = nullptr;
      for (const auto &t : state.tabs) {
        if (!is_internal_page(t.url) && !t.url.empty()) {
          inspected = &t;
          if (!t.tls_version.empty())
            break;
        }
      }
      fCertViewTitle.setColour(p.text);
      fCertViewTitle.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x,
                            .y = py + sy,
                            .maxWidth = body_w,
                            .visible = true});
      py += 30.0f;
      fCertViewSub.setText(
          inspected ? ("Inspecting connection for: " + inspected->url)
                    : "Open any HTTPS website in another tab to inspect live TLS certificate metadata.");
      fCertViewSub.setColour(p.text_muted);
      fCertViewSub.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x,
                          .y = py + sy,
                          .maxWidth = body_w,
                          .visible = true});
      py += 30.0f;
      fCertViewCard.apply({.anchor = scene::anchor::kTopLeft,
                           .x = body_x,
                           .y = py + sy,
                           .width = body_w,
                           .height = 178.0f,
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = 8.0f,
                           .background = p.viewport_card_bg,
                           .border = scene::Border{.colour = p.viewport_card_border,
                                                   .width = 1.0f},
                           .visible = true});
      const bool has_tls = inspected && !inspected->tls_version.empty();
      const bool is_https =
          inspected && inspected->url.rfind("https://", 0) == 0;
      fCertProtoLine.setText(
          "TLS Protocol: " +
          (has_tls ? inspected->tls_version
                   : (is_https ? "HTTPS (verified by engine TLS stack)"
                               : "No active HTTPS session")));
      fCertProtoLine.setColour((has_tls || is_https) ? p.privacy_safe : p.privacy_warn);
      fCertProtoLine.apply({.anchor = scene::anchor::kTopLeft,
                            .x = body_x + 16.0f,
                            .y = py + 14.0f + sy,
                            .maxWidth = body_w - 32.0f,
                            .visible = true});
      const bool tofu_warn =
          inspected &&
          inspected->tls_cipher.find("TOFU CERT CHANGED") != std::string::npos;
      fCertCipherLine.setText(
          "Cipher Suite: " +
          (inspected && !inspected->tls_cipher.empty()
               ? inspected->tls_cipher
               : (state.tls_backend_name + " (AEAD TLS 1.3 preferred)")));
      fCertCipherLine.setColour(tofu_warn ? p.privacy_danger : p.text_dim);
      fCertCipherLine.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x + 16.0f,
                             .y = py + 40.0f + sy,
                             .maxWidth = body_w - 32.0f,
                             .visible = true});
      fCertSubjectLine.setText(
          "Subject: " +
          (inspected && !inspected->tls_subject.empty()
               ? inspected->tls_subject
               : (inspected ? std::string(split_url_domain(inspected->url).host)
                            : std::string("N/A"))));
      fCertSubjectLine.setColour(p.text_dim);
      fCertSubjectLine.apply({.anchor = scene::anchor::kTopLeft,
                              .x = body_x + 16.0f,
                              .y = py + 66.0f + sy,
                              .maxWidth = body_w - 32.0f,
                              .visible = true});
      fCertIssuerLine.setText(
          "Issuer: " +
          (inspected && !inspected->tls_issuer.empty()
               ? inspected->tls_issuer
               : "System / Isolated Profile CA Trust Store"));
      fCertIssuerLine.setColour(p.text_dim);
      fCertIssuerLine.apply({.anchor = scene::anchor::kTopLeft,
                             .x = body_x + 16.0f,
                             .y = py + 92.0f + sy,
                             .maxWidth = body_w - 32.0f,
                             .visible = true});
      fCertFpLine.setText(
          "SHA-256 Fingerprint: " +
          (inspected && !inspected->tls_fingerprint.empty()
               ? inspected->tls_fingerprint
               : "(Open an HTTPS page to capture live X.509 leaf SHA-256 + TOFU pin)"));
      fCertFpLine.setColour(p.text_muted);
      fCertFpLine.apply({.anchor = scene::anchor::kTopLeft,
                         .x = body_x + 16.0f,
                         .y = py + 118.0f + sy,
                         .maxWidth = body_w - 32.0f,
                         .visible = true});
      fCertNetLine.setText(
          std::string("HTTPS-Only: ") + (state.prefs.https_only ? "On" : "Off") +
          "  |  DoH Mode: " + std::to_string(state.prefs.doh_mode) +
          "  |  Isolated NSSDB: " +
          (state.prefs.isolate_nss_certdb ? "Yes" : "System") +
          "  |  Proxy: " +
          (state.prefs.proxy_mode == 3 && !state.prefs.proxy_server.empty()
               ? state.prefs.proxy_server
               : "Direct"));
      fCertNetLine.setColour(p.text_dim);
      fCertNetLine.apply({.anchor = scene::anchor::kTopLeft,
                          .x = body_x + 16.0f,
                          .y = py + 144.0f + sy,
                          .maxWidth = body_w - 32.0f,
                          .visible = true});
      py += 196.0f;
      fCertPrivBtn.configure(
          sink, open_about_privacy{}, "Open Privacy Dashboard (about:privacy)",
          12.0f, body_x, py + sy, 260.0f, 32.0f, 6.0f, p.viewport_card_bg,
          p.button_hover_bg, p.accent,
          scene::Border{.colour = p.accent, .width = 1.0f}, true);
      content_bottom = py + 64.0f;
    }

    if (fScroll.update_extents(height, content_bottom))
      this->markDamaged();
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    f(fHeading);
    f(fSubheading);
    for (auto &d : fDividers) f(d);

    f(fNewtabTitle);
    f(fNewtabSub);
    f(fNewtabSearchBox);
    f(fNewtabSearchIcon);
    f(fNewtabSearchInput);
    f(fNewtabShortcutsLabel);
    for (auto &sc : fShortcuts) f(sc);
    f(fNewtabRecentLabel);
    for (auto &rc : fRecentCards) f(rc);
    f(fNewtabMetaBtn);

    f(fSearchResultsSummary);
    for (auto &r : fSearchResultRows) f(r);

    f(fGenStartupTitle);
    f(fOptRestoreSession);
    f(fGenTabsTitle);
    f(fOptOpenLinksInTabs);
    f(fOptSwitchToNewTabs);
    f(fOptConfirmCloseTabs);
    f(fOptEnableContainers);
    f(fContainerSettingsBtn);

    f(fGenLayoutTitle);
    f(fRadHorizTabs);
    f(fRadVertTabs);
    f(fOptShowBookmarksBar);
    f(fEraSubLabel);
    f(fEraProton);
    f(fEraNova);
    f(fEraPhoton);
    f(fEraAustralis);
    f(fDensityCompact);
    f(fDensityNormal);
    f(fDensityTouch);

    f(fGenAppearTitle);
    f(fAppearThemeSub);
    f(fRadThemeDark);
    f(fRadThemeLight);
    f(fFontsSub);
    f(fFontFamilyLbl);
    f(fFontFamilyDrop);
    f(fFontSizeLbl);
    f(fFontSizeDrop);
    f(fFontsAdvancedBtn);
    f(fZoomSub);
    f(fZoomLbl);
    f(fZoomOutBtn);
    f(fZoomValBtn);
    f(fZoomInBtn);
    f(fOptZoomTextOnly);
    f(fLangSub);
    f(fLangLbl);
    f(fLangCurrentVal);
    f(fLangChooseBtn);
    f(fOptSpellcheck);

    f(fGenFilesTitle);
    f(fDownloadsSub);
    f(fRadDlSaveTo);
    f(fDownloadsInputBox);
    f(fDownloadsDirInput);
    f(fDlPresetDownloads);
    f(fDlPresetDesktop);
    f(fDlPresetTmp);
    f(fRadDlAlwaysAsk);

    f(fGenPerfTitle);
    f(fOptRecPerf);
    f(fOptHwAccel);

    f(fGenBrowsingTitle);
    f(fOptAutoscroll);
    f(fOptSmoothScroll);
    f(fOptCaretBrowsing);
    f(fOptFindAsYouType);

    f(fGenNetworkTitle);
    f(fNetSettingsDesc);
    f(fNetSettingsStatus);
    f(fNetSettingsBtn);

    f(fHomeWindowsTitle);
    f(fHomepageLbl);
    f(fHomepageInputBox);
    f(fHomepageInput);
    f(fHomeUseCurrentBtn);
    f(fHomePresetNewtab);
    f(fHomePresetBlank);
    f(fHomeRestoreBtn);
    f(fNewtabsLbl);
    f(fNewtabsDrop);
    f(fHomeContentTitle);
    f(fOptHomeSearch);
    f(fOptHomeShortcuts);
    f(fOptHomeRecent);
    f(fOpenNewtabPreviewBtn);

    f(fSearchBarTitle);
    f(fRadSearchUnified);
    f(fRadSearchSeparate);
    f(fSearchEngineTitle);
    f(fSearchEngineSub);
    f(fSearchEngineDrop);
    f(fSearchSuggestTitle);
    f(fOptSearchSuggestions);
    f(fAddressBarSuggestTitle);
    f(fAddressBarSuggestSub);
    f(fOptSuggestHistory);
    f(fOptSuggestBookmarks);
    f(fOptSuggestTabs);
    f(fSearchShortcutsTitle);
    f(fSearchShortcutsSub);
    for (auto &r : fShortcutRows) f(r);

    f(fPrivEtpTitle);
    f(fPrivEtpSub);
    f(fEtpStandardCard);
    f(fEtpStrictCard);
    f(fEtpCustomCard);
    f(fOptCustomTrackers);
    f(fOptCustom3pCookies);
    f(fOptCustomPings);
    f(fOptCustomWebrtc);
    f(fPrivWebTitle);
    f(fOptSendGpc);
    f(fOptSendDnt);
    f(fRefererSub);
    f(fRadRefDefault);
    f(fRadRefOrigin);
    f(fRadRefStrip);
    f(fPrivCookiesTitle);
    f(fProfilePathText);
    f(fProfileStatsText);
    f(fPrivacyFeedbackText);
    f(fClearAllBtn);
    f(fClearCookiesBtn);
    f(fSaveNowBtn);
    f(fOptClearCookiesOnClose);
    f(fPrivPassTitle);
    f(fPrivPassSub);
    f(fVaultStatusCard);
    f(fVaultStatusText);
    f(fOptPrimaryPassword);
    f(fChangePrimaryPwBtn);
    f(fVaultLockToggleBtn);
    f(fPrivHistoryTitle);
    f(fHistoryModeLbl);
    f(fHistoryModeDrop);
    f(fOptSaveHistory);
    f(fOptClearHistOnClose);
    f(fOptEphemeralCache);
    f(fClearHistBtn);
    f(fPrivPermTitle);
    for (auto &pr : fPermRows) f(pr);
    f(fOptBlockPopups);
    f(fOptJavascript);
    f(fPrivHttpsTitle);
    f(fPrivHttpsSub);
    f(fRadHttpsAll);
    f(fRadHttpsOff);
    f(fPrivFpTitle);
    f(fPrivFpSub);
    f(fOptFpRfp);
    f(fOptFpCanvas);
    f(fOptFpWebgl);
    f(fOptFpAudio);
    f(fOptFpHardware);
    f(fOptFpTimezone);
    f(fPrivCertTitle);
    f(fPrivCertSub);
    f(fOptIsolateNss);
    f(fViewCertsBtn);
    f(fPrivDohTitle);
    f(fPrivDohSub);
    f(fDohStatusCard);
    f(fDohStatusText);
    f(fRadDohDefault);
    f(fRadDohIncreased);
    f(fRadDohMax);
    f(fRadDohOff);
    f(fDohProvLbl);
    f(fDohProviderDrop);

    f(fBackToGeneralBtn);
    f(fContainersInfoText);
    for (auto &c : fContainerCards) f(c);

    f(fConfigSearchBox);
    f(fConfigSearchIcon);
    f(fConfigSearchInput);
    f(fConfigCountText);
    for (auto &row : fConfigRows) f(row);

    f(fPrivDashTitle);
    f(fPrivDashSub);
    f(fPrivDashStatsCard);
    f(fPrivDashStats1);
    f(fPrivDashStats2);
    f(fPrivDashLibreJs);
    f(fPrivDashAudit);
    f(fPrivDashAuditHint);
    f(fPrivDashPresetLbl);
    f(fPrivPresetStd);
    f(fPrivPresetStrict);
    f(fPrivPresetMax);
    f(fPrivPresetZeroJs);
    f(fPrivDashToolsLbl);
    f(fPrivLibreJsBtn);
    f(fPrivNewIdBtn);
    f(fPrivExportBtn);
    f(fPrivImportBtn);
    f(fPrivTorBtn);
    f(fPrivExpBmBtn);
    f(fPrivImpBmBtn);
    f(fPrivExpBackupBtn);
    f(fPrivImpBackupBtn);
    f(fPrivFiltersLbl);
    f(fPrivFiltersInfo);
    f(fPrivReloadFiltersBtn);
    f(fPrivLogLbl);
    f(fPrivLogClearBtn);
    f(fPrivLogCard);
    for (auto &lr : fPrivLogRows) f(lr);
    f(fPrivDashFeedback);

    f(fCertViewTitle);
    f(fCertViewSub);
    f(fCertViewCard);
    f(fCertProtoLine);
    f(fCertCipherLine);
    f(fCertSubjectLine);
    f(fCertIssuerLine);
    f(fCertFpLine);
    f(fCertNetLine);
    f(fCertPrivBtn);

    f(fAddonInstallCard);
    f(fAddonInstallTitle);
    f(fAddonPathBox);
    f(fAddonPathInput);
    f(fAddonInstallBtn);
    f(fAddonStatusText);
    f(fAddonListTitle);
    f(fAddonEmptyCard);
    f(fAddonEmptyTitle);
    f(fAddonEmptyHint);
    for (auto &ac : fAddonCards) f(ac);
    f(fAddonCompatCard);
    f(fAddonCompatTitle);
    f(fAddonCompatBody1);
    f(fAddonCompatBody2);

    f(fThumb);
  }
};

// Scrollable body inside a classic Firefox about:preferences SubDialog modal.
struct ff_subdialog_body : scene::Node {
  scroll_controller fScroll{};
  std::uint64_t fSyncedRev = 0;
  std::string fLastDraftLang;

  // ---- Connection Settings (1:1 Firefox connection.xhtml) ----
  nodes::Text fConnHeading{"Configure Proxy Access to the Internet", 13.5f, 0u, true};
  ff_radio_row fConnNoProxy{};
  ff_radio_row fConnAutoDetect{};
  ff_radio_row fConnSystem{};
  ff_radio_row fConnManual{};

  nodes::Text fHttpLbl{"HTTP Proxy", 12.5f, 0u, false};
  bordered_box fHttpHostBox{};
  widgets::TextArea<noop_submit> fHttpHostInput{widgets::Theme{}, "127.0.0.1", noop_submit{}};
  nodes::Text fHttpPortLbl{"Port", 12.5f, 0u, false};
  bordered_box fHttpPortBox{};
  widgets::TextArea<noop_submit> fHttpPortInput{widgets::Theme{}, "8080", noop_submit{}};

  ff_checkbox_row fHttpsShareOpt{};

  nodes::Text fHttpsLbl{"HTTPS Proxy", 12.5f, 0u, false};
  bordered_box fHttpsHostBox{};
  widgets::TextArea<noop_submit> fHttpsHostInput{widgets::Theme{}, "127.0.0.1", noop_submit{}};
  nodes::Text fHttpsPortLbl{"Port", 12.5f, 0u, false};
  bordered_box fHttpsPortBox{};
  widgets::TextArea<noop_submit> fHttpsPortInput{widgets::Theme{}, "8080", noop_submit{}};

  nodes::Text fSocksLbl{"SOCKS Host", 12.5f, 0u, false};
  bordered_box fSocksHostBox{};
  widgets::TextArea<noop_submit> fSocksHostInput{widgets::Theme{}, "127.0.0.1", noop_submit{}};
  nodes::Text fSocksPortLbl{"Port", 12.5f, 0u, false};
  bordered_box fSocksPortBox{};
  widgets::TextArea<noop_submit> fSocksPortInput{widgets::Theme{}, "9050", noop_submit{}};

  ff_radio_row fSocksV4Rad{};
  ff_radio_row fSocksV5Rad{};

  ff_radio_row fConnPac{};
  bordered_box fPacBox{};
  widgets::TextArea<noop_submit> fPacInput{
      widgets::Theme{}, "https://example.org/proxy.pac", noop_submit{}};
  callback_pill_button fPacReloadBtn{};

  nodes::Box<> fConnDiv{0u};
  nodes::Text fNoProxyLbl{"No proxy for", 13.0f, 0u, true};
  bordered_box fNoProxyBox{};
  widgets::TextArea<noop_submit> fNoProxyInput{
      widgets::Theme{}, ".mozilla.org, .net.nz, 192.168.1.0/24", noop_submit{}};
  nodes::Text fNoProxyEx1{"Example: .mozilla.org, .net.nz, 192.168.1.0/24", 11.5f, 0u, false};
  nodes::Text fNoProxyEx2{"Connections to localhost, 127.0.0.1/8, and ::1 are never proxied.", 11.5f, 0u, false};

  ff_checkbox_row fAutologinOpt{};
  ff_checkbox_row fSocksDnsOpt{};

  // ---- Fonts SubDialog (1:1 Firefox fonts.xhtml) ----
  nodes::Text fFontPropLbl{"Proportional", 13.0f, 0u, false};
  ff_dropdown_btn fFontPropDrop{};
  nodes::Text fFontPropSzLbl{"Size", 13.0f, 0u, false};
  ff_dropdown_btn fFontPropSzDrop{};
  nodes::Text fFontSerifLbl{"Serif", 13.0f, 0u, false};
  ff_dropdown_btn fFontSerifDrop{};
  nodes::Text fFontSansLbl{"Sans-serif", 13.0f, 0u, false};
  ff_dropdown_btn fFontSansDrop{};
  nodes::Text fFontMonoLbl{"Monospace", 13.0f, 0u, false};
  ff_dropdown_btn fFontMonoDrop{};
  nodes::Text fFontMonoSzLbl{"Size", 13.0f, 0u, false};
  ff_dropdown_btn fFontMonoSzDrop{};
  nodes::Text fFontMinLbl{"Minimum font size", 13.0f, 0u, false};
  ff_dropdown_btn fFontMinDrop{};
  ff_checkbox_row fFontAllowPagesOpt{};

  // ---- Languages SubDialog ----
  nodes::Text fLangDesc{"Choose languages for displaying web pages, in order of preference.", 12.5f, 0u, false};
  std::array<ff_radio_row, 6> fLangPresetRads{};
  nodes::Text fLangCustomLbl{"Custom Accept-Language header:", 12.5f, 0u, true};
  bordered_box fLangCustomBox{};
  widgets::TextArea<noop_submit> fLangCustomInput{
      widgets::Theme{}, "en-US,en", noop_submit{}};

  // ---- Clear Data SubDialog ----
  nodes::Text fClearDesc{"Clearing cookies and site data may sign you out of websites.", 12.5f, 0u, false};
  ff_checkbox_row fClearCookiesOpt{};
  ff_checkbox_row fClearCacheOpt{};
  ff_checkbox_row fClearHistoryOpt{};

  // ---- Permissions SubDialog ----
  nodes::Text fPermDesc{"", 12.5f, 0u, false};
  ff_radio_row fPermRad0{};
  ff_radio_row fPermRad1{};
  ff_radio_row fPermRad2{};

  // ---- Primary Password SubDialog (1:1 Firefox changemp.xhtml / removemp.xhtml) ----
  nodes::Text fPwDesc{"", 12.5f, 0u, false};
  nodes::Text fPwCryptoNote{
      "Encrypted locally in vault.pbenc via PBKDF2-HMAC-SHA256 (310,000 iterations) + ChaCha20-Poly1305 AEAD. Zero OS keyring access.",
      11.5f, 0u, false};
  nodes::Text fPwCurLbl{"Current password:", 12.5f, 0u, true};
  bordered_box fPwCurBox{};
  widgets::TextArea<noop_submit> fPwCurInput{
      widgets::Theme{}, "Enter current Primary Password", noop_submit{}};
  nodes::Text fPwNewLbl{"Enter new password:", 12.5f, 0u, true};
  bordered_box fPwNewBox{};
  widgets::TextArea<noop_submit> fPwNewInput{
      widgets::Theme{}, "At least 4 characters", noop_submit{}};
  nodes::Text fPwConfLbl{"Re-enter password:", 12.5f, 0u, true};
  bordered_box fPwConfBox{};
  widgets::TextArea<noop_submit> fPwConfInput{
      widgets::Theme{}, "Confirm new Primary Password", noop_submit{}};
  nodes::Text fPwErrorText{"", 12.5f, 0u, true};

  // ---- Certificate Manager SubDialog (Profile-Local NSS Isolation) ----
  nodes::Text fCertDesc{
      "Progressive Browser isolates its TLS certificate store inside each profile so host ~/.pki/nssdb is never read or modified.",
      12.5f, 0u, false};
  bordered_box fCertInfoCard{};
  nodes::Text fCertModeText{"", 13.0f, 0u, true};
  nodes::Text fCertPathText{"", 12.0f, 0u, false};
  nodes::Text fCertEnvText{"", 11.5f, 0u, false};
  nodes::Text fCertNoteText{
      "Stage 1b patch 0105 enforces PB_PROFILE_NSS_DIR inside crypto::GetDefaultNSSConfigDirectory() and NSS_NoDB_Init() in --ephemeral mode.",
      11.5f, 0u, false};

  // ---- Image Format & Extension Blocking SubDialog ----
  nodes::Text fImgDesc{
      "Block images by format, MIME type, or extension (URL/data-URI cancel + Accept negotiation + Content-Type drop).",
      12.5f, 0u, false};
  ff_checkbox_row fImgAllOpt{};
  nodes::Text fImgFormatsLbl{"Block specific image formats:", 13.0f, 0u, true};
  ff_checkbox_row fImgWebpOpt{};
  ff_checkbox_row fImgAvifOpt{};
  ff_checkbox_row fImgGifOpt{};
  ff_checkbox_row fImgSvgOpt{};
  ff_checkbox_row fImgPngOpt{};
  ff_checkbox_row fImgJpegOpt{};
  ff_checkbox_row fImgBmpIcoOpt{};
  nodes::Box<> fImgDiv{0u};
  nodes::Text fImgCustomLbl{
      "Additional blocked extensions (comma- or space-separated):", 12.5f, 0u,
      true};
  bordered_box fImgCustomBox{};
  widgets::TextArea<noop_submit> fImgCustomInput{
      widgets::Theme{}, "e.g. heic, heif, jxl, tiff, psd, qoi", noop_submit{}};
  nodes::Text fImgCustomHint{
      "Matches URL path extensions, CDN query params (?format=...), data:image/..., and HTTP Content-Type / Content-Disposition.",
      11.5f, 0u, false};
  ff_checkbox_row fImgStripAcceptOpt{};

  nodes::Box<> fThumb{0u};

  ff_subdialog_body() {
    this->fState.fMasking = true;
    fHttpHostInput.setSingleLine(true);
    fHttpPortInput.setSingleLine(true);
    fHttpsHostInput.setSingleLine(true);
    fHttpsPortInput.setSingleLine(true);
    fSocksHostInput.setSingleLine(true);
    fSocksPortInput.setSingleLine(true);
    fPacInput.setSingleLine(true);
    fNoProxyInput.setSingleLine(true);
    fLangCustomInput.setSingleLine(true);
    fPwCurInput.setSingleLine(true);
    fPwNewInput.setSingleLine(true);
    fPwConfInput.setSingleLine(true);
    fImgCustomInput.setSingleLine(true);
    fPwDesc.setElided(true);
    fPwCryptoNote.setElided(true);
    fPwErrorText.setElided(true);
    fCertDesc.setElided(true);
    fCertModeText.setElided(true);
    fCertPathText.setElided(true);
    fCertEnvText.setElided(true);
    fCertNoteText.setElided(true);
    fImgDesc.setElided(true);
    fImgCustomHint.setElided(true);
    fNoProxyEx1.setElided(true);
    fNoProxyEx2.setElided(true);
    fLangDesc.setElided(true);
    fClearDesc.setElided(true);
    fPermDesc.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  [[nodiscard]] commit_connection_settings
  build_connection_commit(int mode, bool https_sharing, int socks_ver,
                          bool autologin, bool socks_remote_dns,
                          bool close_dialog) const {
    return commit_connection_settings{
        .mode = mode,
        .http_host = fHttpHostInput.plainText(),
        .http_port = parse_port_text(fHttpPortInput.plainText()),
        .https_sharing = https_sharing,
        .https_host = fHttpsHostInput.plainText(),
        .https_port = parse_port_text(fHttpsPortInput.plainText()),
        .socks_host = fSocksHostInput.plainText(),
        .socks_port = parse_port_text(fSocksPortInput.plainText()),
        .socks_version = socks_ver,
        .pac_url = fPacInput.plainText(),
        .bypass_list = fNoProxyInput.plainText(),
        .autologin = autologin,
        .socks_remote_dns = socks_remote_dns,
        .close_dialog = close_dialog,
    };
  }

  [[nodiscard]] std::string current_languages_text() const {
    return fLangCustomInput.plainText();
  }

  [[nodiscard]] std::string current_image_extensions_text() const {
    return fImgCustomInput.plainText();
  }

  [[nodiscard]] commit_primary_password
  build_primary_password_commit(int mode) const {
    return commit_primary_password{
        .mode = mode,
        .current_pw = fPwCurInput.plainText(),
        .new_pw = fPwNewInput.plainText(),
        .confirm_pw = fPwConfInput.plainText(),
    };
  }

  void hide_all() {
    fConnHeading.apply({.visible = false});
    fConnNoProxy.hide();
    fConnAutoDetect.hide();
    fConnSystem.hide();
    fConnManual.hide();
    fHttpLbl.apply({.visible = false});
    fHttpHostBox.apply({.visible = false});
    fHttpHostInput.apply({.visible = false});
    fHttpPortLbl.apply({.visible = false});
    fHttpPortBox.apply({.visible = false});
    fHttpPortInput.apply({.visible = false});
    fHttpsShareOpt.hide();
    fHttpsLbl.apply({.visible = false});
    fHttpsHostBox.apply({.visible = false});
    fHttpsHostInput.apply({.visible = false});
    fHttpsPortLbl.apply({.visible = false});
    fHttpsPortBox.apply({.visible = false});
    fHttpsPortInput.apply({.visible = false});
    fSocksLbl.apply({.visible = false});
    fSocksHostBox.apply({.visible = false});
    fSocksHostInput.apply({.visible = false});
    fSocksPortLbl.apply({.visible = false});
    fSocksPortBox.apply({.visible = false});
    fSocksPortInput.apply({.visible = false});
    fSocksV4Rad.hide();
    fSocksV5Rad.hide();
    fConnPac.hide();
    fPacBox.apply({.visible = false});
    fPacInput.apply({.visible = false});
    fPacReloadBtn.apply({.visible = false});
    fConnDiv.apply({.visible = false});
    fNoProxyLbl.apply({.visible = false});
    fNoProxyBox.apply({.visible = false});
    fNoProxyInput.apply({.visible = false});
    fNoProxyEx1.apply({.visible = false});
    fNoProxyEx2.apply({.visible = false});
    fAutologinOpt.hide();
    fSocksDnsOpt.hide();

    fFontPropLbl.apply({.visible = false});
    fFontPropDrop.hide();
    fFontPropSzLbl.apply({.visible = false});
    fFontPropSzDrop.hide();
    fFontSerifLbl.apply({.visible = false});
    fFontSerifDrop.hide();
    fFontSansLbl.apply({.visible = false});
    fFontSansDrop.hide();
    fFontMonoLbl.apply({.visible = false});
    fFontMonoDrop.hide();
    fFontMonoSzLbl.apply({.visible = false});
    fFontMonoSzDrop.hide();
    fFontMinLbl.apply({.visible = false});
    fFontMinDrop.hide();
    fFontAllowPagesOpt.hide();

    fLangDesc.apply({.visible = false});
    for (auto &r : fLangPresetRads) r.hide();
    fLangCustomLbl.apply({.visible = false});
    fLangCustomBox.apply({.visible = false});
    fLangCustomInput.apply({.visible = false});

    fClearDesc.apply({.visible = false});
    fClearCookiesOpt.hide();
    fClearCacheOpt.hide();
    fClearHistoryOpt.hide();

    fPermDesc.apply({.visible = false});
    fPermRad0.hide();
    fPermRad1.hide();
    fPermRad2.hide();

    fPwDesc.apply({.visible = false});
    fPwCryptoNote.apply({.visible = false});
    fPwCurLbl.apply({.visible = false});
    fPwCurBox.apply({.visible = false});
    fPwCurInput.apply({.visible = false});
    fPwNewLbl.apply({.visible = false});
    fPwNewBox.apply({.visible = false});
    fPwNewInput.apply({.visible = false});
    fPwConfLbl.apply({.visible = false});
    fPwConfBox.apply({.visible = false});
    fPwConfInput.apply({.visible = false});
    fPwErrorText.apply({.visible = false});

    fCertDesc.apply({.visible = false});
    fCertInfoCard.apply({.visible = false});
    fCertModeText.apply({.visible = false});
    fCertPathText.apply({.visible = false});
    fCertEnvText.apply({.visible = false});
    fCertNoteText.apply({.visible = false});

    fImgDesc.apply({.visible = false});
    fImgAllOpt.hide();
    fImgFormatsLbl.apply({.visible = false});
    fImgWebpOpt.hide();
    fImgAvifOpt.hide();
    fImgGifOpt.hide();
    fImgSvgOpt.hide();
    fImgPngOpt.hide();
    fImgJpegOpt.hide();
    fImgBmpIcoOpt.hide();
    fImgDiv.apply({.visible = false});
    fImgCustomLbl.apply({.visible = false});
    fImgCustomBox.apply({.visible = false});
    fImgCustomInput.apply({.visible = false});
    fImgCustomHint.apply({.visible = false});
    fImgStripAcceptOpt.hide();
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, float x, float y, float width,
                 float height) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = true});

    if (fSyncedRev != state.prefs_dialog_rev) {
      fSyncedRev = state.prefs_dialog_rev;
      fScroll.reset();
      fHttpHostInput.setText(state.prefs.proxy_http_host);
      fHttpPortInput.setText(state.prefs.proxy_http_port > 0
                                 ? std::to_string(state.prefs.proxy_http_port)
                                 : std::string{});
      fHttpsHostInput.setText(state.prefs.proxy_https_host);
      fHttpsPortInput.setText(state.prefs.proxy_https_port > 0
                                  ? std::to_string(state.prefs.proxy_https_port)
                                  : std::string{});
      fSocksHostInput.setText(state.prefs.proxy_socks_host);
      fSocksPortInput.setText(state.prefs.proxy_socks_port > 0
                                  ? std::to_string(state.prefs.proxy_socks_port)
                                  : std::string{});
      fPacInput.setText(state.prefs.proxy_pac_url);
      fNoProxyInput.setText(state.prefs.proxy_bypass_list);
      fLangCustomInput.setText(state.draft_accept_languages);
      fLastDraftLang = state.draft_accept_languages;
      fPwCurInput.setText({});
      fPwNewInput.setText({});
      fPwConfInput.setText({});
      fImgCustomInput.setText(state.prefs.image_blocked_extensions);
    }

    hide_all();

    const bool dark = (state.scheme == color_scheme::dark);
    const float sy = -fScroll.offset;
    const float pad = 20.0f;
    const float bw = std::max(200.0f, width - pad * 2.0f - 8.0f);
    float cy = 14.0f;

    const auto place_input = [&](bordered_box &box,
                                 widgets::TextArea<noop_submit> &inp, float ix,
                                 float iy, float iw, bool enabled = true) {
      const colour bg = enabled ? ff_input_bg(dark)
                                : (dark ? 0xFF23222Bu : 0xFFF2F2F5u);
      const colour bd = enabled ? ff_input_border(dark)
                                : (dark ? 0xFF42414Du : 0xFFCFCFD8u);
      box.apply({.anchor = scene::anchor::kTopLeft,
                 .x = ix,
                 .y = iy + sy,
                 .width = iw,
                 .height = 26.0f,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = 4.0f,
                 .background = bg,
                 .border = scene::Border{.colour = bd, .width = 1.0f},
                 .visible = true});
      widgets::Theme th{};
      th.fSurface = bg;
      th.fText = enabled ? p.text : p.text_muted;
      th.fTextDim = p.text_dim;
      th.fTextFaint = p.text_muted;
      th.fAccent = p.accent;
      th.fCorner = 0.0f;
      th.fFontSize = 12.5f;
      th.fPaddingX = 6.0f;
      inp.setTheme(th);
      inp.setFontSize(12.5f);
      inp.apply({.anchor = scene::anchor::kTopLeft,
                 .x = ix + 4.0f,
                 .y = textarea_top_for_center(iy + 13.0f + sy, 12.5f),
                 .width = std::max(20.0f, iw - 8.0f),
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = true});
    };

    const prefs_dialog dlg = state.active_prefs_dialog;

    // ---- 1. Connection Settings (1:1 Firefox connection.xhtml) ----
    if (dlg == prefs_dialog::connection) {
      cy = 10.0f;
      fConnHeading.setColour(p.text);
      fConnHeading.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad,
                          .y = cy + sy,
                          .visible = true});
      cy += 22.0f;

      fConnNoProxy.configure(sink, p, dark, "No proxy", "",
                             state.draft_proxy_mode == 0,
                             set_draft_proxy_mode{0}, pad, cy + sy, bw);
      cy += 26.0f;
      fConnAutoDetect.configure(
          sink, p, dark, "Auto-detect proxy settings for this network", "",
          state.draft_proxy_mode == 1, set_draft_proxy_mode{1}, pad, cy + sy,
          bw);
      cy += 26.0f;
      fConnSystem.configure(sink, p, dark, "Use system proxy settings", "",
                            state.draft_proxy_mode == 2,
                            set_draft_proxy_mode{2}, pad, cy + sy, bw);
      cy += 26.0f;
      fConnManual.configure(sink, p, dark, "Manual proxy configuration", "",
                            state.draft_proxy_mode == 3,
                            set_draft_proxy_mode{3}, pad, cy + sy, bw);
      cy += 30.0f;

      const bool man_on = (state.draft_proxy_mode == 3);
      const bool https_on = man_on && !state.draft_proxy_https_sharing;
      const float ix = pad + 26.0f;
      const float lbl_w = 88.0f;
      const float port_lbl_w = 34.0f;
      const float port_w = 68.0f;
      const float host_w =
          std::max(100.0f, bw - 26.0f - lbl_w - port_lbl_w - port_w - 22.0f);
      const float host_x = ix + lbl_w;
      const float plbl_x = host_x + host_w + 10.0f;
      const float port_x = plbl_x + port_lbl_w + 4.0f;

      // HTTP Proxy + Port
      fHttpLbl.setColour(man_on ? p.text : p.text_muted);
      fHttpLbl.apply({.anchor = scene::anchor::kTopLeft,
                      .x = ix,
                      .y = cy + 5.0f + sy,
                      .visible = true});
      place_input(fHttpHostBox, fHttpHostInput, host_x, cy, host_w, man_on);
      fHttpPortLbl.setColour(man_on ? p.text : p.text_muted);
      fHttpPortLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = plbl_x,
                          .y = cy + 5.0f + sy,
                          .visible = true});
      place_input(fHttpPortBox, fHttpPortInput, port_x, cy, port_w, man_on);
      cy += 31.0f;

      // Also use this proxy for HTTPS
      fHttpsShareOpt.configure(
          sink, p, dark, "Also use this proxy for HTTPS", "",
          state.draft_proxy_https_sharing, toggle_draft_proxy_https_sharing{},
          host_x - 4.0f, cy + sy, bw - (host_x - pad) + 4.0f);
      cy += 28.0f;

      // HTTPS Proxy + Port
      fHttpsLbl.setColour(https_on ? p.text : p.text_muted);
      fHttpsLbl.apply({.anchor = scene::anchor::kTopLeft,
                       .x = ix,
                       .y = cy + 5.0f + sy,
                       .visible = true});
      place_input(fHttpsHostBox, fHttpsHostInput, host_x, cy, host_w, https_on);
      fHttpsPortLbl.setColour(https_on ? p.text : p.text_muted);
      fHttpsPortLbl.apply({.anchor = scene::anchor::kTopLeft,
                           .x = plbl_x,
                           .y = cy + 5.0f + sy,
                           .visible = true});
      place_input(fHttpsPortBox, fHttpsPortInput, port_x, cy, port_w, https_on);
      cy += 32.0f;

      // SOCKS Host + Port
      fSocksLbl.setColour(man_on ? p.text : p.text_muted);
      fSocksLbl.apply({.anchor = scene::anchor::kTopLeft,
                       .x = ix,
                       .y = cy + 5.0f + sy,
                       .visible = true});
      place_input(fSocksHostBox, fSocksHostInput, host_x, cy, host_w, man_on);
      fSocksPortLbl.setColour(man_on ? p.text : p.text_muted);
      fSocksPortLbl.apply({.anchor = scene::anchor::kTopLeft,
                           .x = plbl_x,
                           .y = cy + 5.0f + sy,
                           .visible = true});
      place_input(fSocksPortBox, fSocksPortInput, port_x, cy, port_w, man_on);
      cy += 30.0f;

      // SOCKS v4 / SOCKS v5
      fSocksV4Rad.configure(sink, p, dark, "SOCKS v4", "",
                            state.draft_proxy_socks_version == 4,
                            set_draft_proxy_socks_version{4}, host_x - 4.0f,
                            cy + sy, 112.0f);
      fSocksV5Rad.configure(sink, p, dark, "SOCKS v5", "",
                            state.draft_proxy_socks_version != 4,
                            set_draft_proxy_socks_version{5}, host_x + 116.0f,
                            cy + sy, 112.0f);
      cy += 30.0f;

      // Automatic proxy configuration URL + Reload
      fConnPac.configure(sink, p, dark, "Automatic proxy configuration URL", "",
                         state.draft_proxy_mode == 4, set_draft_proxy_mode{4},
                         pad, cy + sy, bw);
      cy += 28.0f;
      const bool pac_on = (state.draft_proxy_mode == 4);
      const float reload_w = 78.0f;
      const float pac_w = std::max(120.0f, bw - 26.0f - reload_w - 8.0f);
      place_input(fPacBox, fPacInput, ix, cy, pac_w, pac_on);
      const int d_mode = state.draft_proxy_mode;
      const bool d_share = state.draft_proxy_https_sharing;
      const int d_sver = state.draft_proxy_socks_version;
      const bool d_auto = state.draft_proxy_autologin;
      const bool d_rdns = state.draft_proxy_socks_remote_dns;
      fPacReloadBtn.configure(
          [this, sink, d_mode, d_share, d_sver, d_auto, d_rdns]() {
            if (sink)
              sink->ask(build_connection_commit(d_mode, d_share, d_sver, d_auto,
                                                d_rdns, false));
          },
          "Reload", 12.0f, ix + pac_w + 8.0f, cy + sy, reload_w, 26.0f, 4.0f,
          ff_btn_bg(dark), ff_btn_hover(dark), pac_on ? p.text : p.text_muted,
          scene::Border{.colour = ff_input_border(dark), .width = 1.0f}, true);
      cy += 34.0f;

      fConnDiv.setColour(p.chrome_separator);
      fConnDiv.apply({.anchor = scene::anchor::kTopLeft,
                      .x = pad,
                      .y = cy + sy,
                      .width = bw,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});
      cy += 9.0f;

      // No proxy for
      fNoProxyLbl.setColour(p.text);
      fNoProxyLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + sy,
                         .visible = true});
      cy += 19.0f;
      place_input(fNoProxyBox, fNoProxyInput, pad, cy, bw, true);
      cy += 30.0f;
      fNoProxyEx1.setColour(p.text_muted);
      fNoProxyEx1.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + sy,
                         .maxWidth = bw,
                         .visible = true});
      cy += 16.0f;
      fNoProxyEx2.setColour(p.text_muted);
      fNoProxyEx2.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + sy,
                         .maxWidth = bw,
                         .visible = true});
      cy += 21.0f;

      fAutologinOpt.configure(
          sink, p, dark, "Do not prompt for authentication if password is saved",
          "", state.draft_proxy_autologin, toggle_draft_proxy_autologin{}, pad,
          cy + sy, bw);
      cy += 28.0f;
      fSocksDnsOpt.configure(
          sink, p, dark, "Proxy DNS when using SOCKS v5", "",
          state.draft_proxy_socks_remote_dns,
          toggle_draft_proxy_socks_remote_dns{}, pad, cy + sy, bw);
      cy += 34.0f;
    }

    // ---- 2. Fonts SubDialog (1:1 Firefox fonts.xhtml) ----
    if (dlg == prefs_dialog::fonts) {
      const float lbl_w = 136.0f;
      const float drop_w = std::max(140.0f, bw - lbl_w - 118.0f);
      const float sz_lbl_x = pad + lbl_w + drop_w + 12.0f;
      const float sz_drop_x = sz_lbl_x + 36.0f;
      const float sz_drop_w = 68.0f;

      fFontPropLbl.setColour(p.text);
      fFontPropLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad,
                          .y = cy + 6.0f + sy,
                          .visible = true});
      fFontPropDrop.configure(sink, p, state.prefs.default_font_family,
                              cycle_default_font_family{}, pad + lbl_w, cy + sy,
                              drop_w, 30.0f);
      fFontPropSzLbl.setColour(p.text_dim);
      fFontPropSzLbl.apply({.anchor = scene::anchor::kTopLeft,
                            .x = sz_lbl_x,
                            .y = cy + 6.0f + sy,
                            .visible = true});
      fFontPropSzDrop.configure(sink, p,
                                std::to_string(state.prefs.default_font_size),
                                cycle_default_font_size{}, sz_drop_x, cy + sy,
                                sz_drop_w, 30.0f);
      cy += 40.0f;

      fFontSerifLbl.setColour(p.text);
      fFontSerifLbl.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad,
                           .y = cy + 6.0f + sy,
                           .visible = true});
      fFontSerifDrop.configure(sink, p, state.prefs.font_serif,
                               cycle_font_serif{}, pad + lbl_w, cy + sy,
                               bw - lbl_w, 30.0f);
      cy += 40.0f;

      fFontSansLbl.setColour(p.text);
      fFontSansLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad,
                          .y = cy + 6.0f + sy,
                          .visible = true});
      fFontSansDrop.configure(sink, p, state.prefs.font_sans, cycle_font_sans{},
                              pad + lbl_w, cy + sy, bw - lbl_w, 30.0f);
      cy += 40.0f;

      fFontMonoLbl.setColour(p.text);
      fFontMonoLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad,
                          .y = cy + 6.0f + sy,
                          .visible = true});
      fFontMonoDrop.configure(sink, p, state.prefs.font_monospace,
                              cycle_font_monospace{}, pad + lbl_w, cy + sy,
                              drop_w, 30.0f);
      fFontMonoSzLbl.setColour(p.text_dim);
      fFontMonoSzLbl.apply({.anchor = scene::anchor::kTopLeft,
                            .x = sz_lbl_x,
                            .y = cy + 6.0f + sy,
                            .visible = true});
      fFontMonoSzDrop.configure(sink, p,
                                std::to_string(state.prefs.font_monospace_size),
                                cycle_font_monospace_size{}, sz_drop_x, cy + sy,
                                sz_drop_w, 30.0f);
      cy += 40.0f;

      fFontMinLbl.setColour(p.text);
      fFontMinLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + 6.0f + sy,
                         .visible = true});
      fFontMinDrop.configure(
          sink, p,
          state.prefs.font_min_size == 0
              ? "None"
              : (std::to_string(state.prefs.font_min_size) + " px"),
          cycle_font_min_size{}, pad + lbl_w, cy + sy, 140.0f, 30.0f);
      cy += 44.0f;

      fFontAllowPagesOpt.configure(
          sink, p, dark,
          "Allow pages to choose their own fonts, instead of your selections above",
          "", state.prefs.fonts_allow_pages, toggle_pref_fonts_allow_pages{},
          pad, cy + sy, bw);
      cy += 38.0f;
    }

    // ---- 3. Webpage Language Settings SubDialog ----
    if (dlg == prefs_dialog::languages) {
      if (fLastDraftLang != state.draft_accept_languages) {
        fLastDraftLang = state.draft_accept_languages;
        fLangCustomInput.setText(state.draft_accept_languages);
      }
      fLangDesc.setColour(p.text_dim);
      fLangDesc.apply({.anchor = scene::anchor::kTopLeft,
                       .x = pad,
                       .y = cy + sy,
                       .maxWidth = bw,
                       .visible = true});
      cy += 28.0f;

      struct lang_preset {
        const char *label;
        const char *code;
      };
      static constexpr std::array<lang_preset, 6> kPresets{{
          {"English (United States)  [en-US, en]", "en-US,en"},
          {"Russian  [ru-RU, ru, en-US, en]", "ru-RU,ru,en-US,en"},
          {"German  [de-DE, de, en]", "de-DE,de,en"},
          {"French  [fr-FR, fr, en]", "fr-FR,fr,en"},
          {"Japanese  [ja-JP, ja, en]", "ja-JP,ja,en"},
          {"Spanish  [es-ES, es, en]", "es-ES,es,en"},
      }};
      for (std::size_t i = 0; i < kPresets.size(); ++i) {
        fLangPresetRads[i].configure(
            sink, p, dark, kPresets[i].label, "",
            state.draft_accept_languages == kPresets[i].code,
            set_draft_languages{kPresets[i].code}, pad, cy + sy, bw);
        cy += 30.0f;
      }
      cy += 10.0f;
      fLangCustomLbl.setColour(p.text);
      fLangCustomLbl.apply({.anchor = scene::anchor::kTopLeft,
                            .x = pad,
                            .y = cy + sy,
                            .visible = true});
      cy += 20.0f;
      place_input(fLangCustomBox, fLangCustomInput, pad, cy, bw, true);
      cy += 42.0f;
    }

    // ---- 4. Clear Data SubDialog (1:1 Firefox clearSiteData) ----
    if (dlg == prefs_dialog::clear_data) {
      fClearDesc.setColour(p.text_dim);
      fClearDesc.apply({.anchor = scene::anchor::kTopLeft,
                        .x = pad,
                        .y = cy + sy,
                        .maxWidth = bw,
                        .visible = true});
      cy += 30.0f;
      fClearCookiesOpt.configure(
          sink, p, dark, "Cookies and Site Data",
          "Clears cookies across Default and all Multi-Account Containers.",
          state.clear_data_cookies, toggle_clear_data_opt{0}, pad, cy + sy, bw);
      cy += 48.0f;
      fClearCacheOpt.configure(
          sink, p, dark, "Cached Web Content",
          "Clears temporary cached web pages and files.",
          state.clear_data_cache, toggle_clear_data_opt{1}, pad, cy + sy, bw);
      cy += 48.0f;
      fClearHistoryOpt.configure(
          sink, p, dark, "Browsing & download history",
          "Clears saved history.json and recent activity tiles.",
          state.clear_data_history, toggle_clear_data_opt{2}, pad, cy + sy, bw);
      cy += 52.0f;
    }

    // ---- 5. Permissions SubDialog (1:1 Firefox sitePermissions) ----
    if (dlg == prefs_dialog::perm_location || dlg == prefs_dialog::perm_camera ||
        dlg == prefs_dialog::perm_microphone ||
        dlg == prefs_dialog::perm_notifications ||
        dlg == prefs_dialog::perm_autoplay ||
        dlg == prefs_dialog::perm_clipboard) {
      const bool is_autoplay = (dlg == prefs_dialog::perm_autoplay);
      fPermDesc.setText(
          is_autoplay
              ? "Default policy for automatic media playback (live Chromium setting):"
              : "Choose default policy for websites requesting access (live Chromium setting):");
      fPermDesc.setColour(p.text_dim);
      fPermDesc.apply({.anchor = scene::anchor::kTopLeft,
                       .x = pad,
                       .y = cy + sy,
                       .maxWidth = bw,
                       .visible = true});
      cy += 30.0f;

      if (is_autoplay) {
        fPermRad0.configure(sink, p, dark, "Allow Audio and Video",
                            "Websites can autoplay media with sound.",
                            state.draft_perm_value == 0,
                            set_draft_perm_value{0}, pad, cy + sy, bw);
        cy += 46.0f;
        fPermRad1.configure(sink, p, dark, "Block Audio",
                            "Mute or block automatic audio playback by default.",
                            state.draft_perm_value == 1,
                            set_draft_perm_value{1}, pad, cy + sy, bw);
        cy += 46.0f;
        fPermRad2.configure(sink, p, dark, "Block Audio and Video",
                            "Prevent websites from automatically playing media.",
                            state.draft_perm_value == 2,
                            set_draft_perm_value{2}, pad, cy + sy, bw);
        cy += 48.0f;
      } else {
        fPermRad0.configure(sink, p, dark, "Always Ask",
                            "Prompt before granting websites access.",
                            state.draft_perm_value == 3,
                            set_draft_perm_value{3}, pad, cy + sy, bw);
        cy += 46.0f;
        fPermRad1.configure(sink, p, dark, "Block new requests",
                            "Automatically deny new websites requesting access.",
                            state.draft_perm_value == 2,
                            set_draft_perm_value{2}, pad, cy + sy, bw);
        cy += 46.0f;
        fPermRad2.configure(sink, p, dark, "Allow",
                            "Allow websites to access without prompting.",
                            state.draft_perm_value == 1,
                            set_draft_perm_value{1}, pad, cy + sy, bw);
        cy += 48.0f;
      }
    }

    // ---- 6. Primary Password SubDialog (1:1 Firefox changemp / removemp) ----
    if (dlg == prefs_dialog::primary_password) {
      const int mode = state.vault_dialog_mode;
      fPwDesc.setText(
          mode == 0
              ? "A Primary Password encrypts your 256-bit autonomous profile key and local vault without using any OS keyring."
              : (mode == 1
                     ? "Enter your current Primary Password and choose a new one (existing 256-bit profile key is preserved)."
                     : (mode == 2
                            ? "Enter your current Primary Password to remove vault protection and delete vault.pbenc."
                            : "Enter your Primary Password to decrypt vault.pbenc and unlock your autonomous profile key.")));
      fPwDesc.setColour(p.text_dim);
      fPwDesc.apply({.anchor = scene::anchor::kTopLeft,
                     .x = pad,
                     .y = cy + sy,
                     .maxWidth = bw,
                     .visible = true});
      cy += 24.0f;
      fPwCryptoNote.setColour(p.text_muted);
      fPwCryptoNote.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad,
                           .y = cy + sy,
                           .maxWidth = bw,
                           .visible = true});
      cy += 28.0f;

      if (mode != 0) {
        fPwCurLbl.setColour(p.text);
        fPwCurLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + sy,
                         .visible = true});
        cy += 20.0f;
        place_input(fPwCurBox, fPwCurInput, pad, cy, bw, true);
        cy += 36.0f;
      }
      if (mode == 0 || mode == 1) {
        fPwNewLbl.setColour(p.text);
        fPwNewLbl.apply({.anchor = scene::anchor::kTopLeft,
                         .x = pad,
                         .y = cy + sy,
                         .visible = true});
        cy += 20.0f;
        place_input(fPwNewBox, fPwNewInput, pad, cy, bw, true);
        cy += 36.0f;

        fPwConfLbl.setColour(p.text);
        fPwConfLbl.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad,
                          .y = cy + sy,
                          .visible = true});
        cy += 20.0f;
        place_input(fPwConfBox, fPwConfInput, pad, cy, bw, true);
        cy += 36.0f;
      }
      if (!state.vault_status_msg.empty()) {
        fPwErrorText.setText(state.vault_status_msg);
        fPwErrorText.setColour(0xFFFF6B6Bu);
        fPwErrorText.apply({.anchor = scene::anchor::kTopLeft,
                            .x = pad,
                            .y = cy + sy,
                            .maxWidth = bw,
                            .visible = true});
        cy += 24.0f;
      }
    }

    // ---- 7. Certificate Manager SubDialog (Profile-Local NSS Isolation) ----
    if (dlg == prefs_dialog::certificates) {
      fCertDesc.setColour(p.text_dim);
      fCertDesc.apply({.anchor = scene::anchor::kTopLeft,
                       .x = pad,
                       .y = cy + sy,
                       .maxWidth = bw,
                       .visible = true});
      cy += 30.0f;

      fCertInfoCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = pad,
           .y = cy + sy,
           .width = bw,
           .height = 92.0f,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 6.0f,
           .background = p.viewport_card_bg,
           .border = scene::Border{.colour = p.viewport_card_border,
                                   .width = 1.0f},
           .visible = true});
      fCertModeText.setText(
          state.prefs.isolate_nss_certdb
              ? (state.ephemeral_mode
                     ? "Mode: Ephemeral RAM-Only (NSS_NoDB_Init — zero disk state)"
                     : "Mode: Profile-Local Isolated NSS DB (0700 permissions)")
              : "Mode: Host Shared (~/.pki/nssdb — isolation disabled)");
      fCertModeText.setColour(state.prefs.isolate_nss_certdb ? p.accent : p.text);
      fCertModeText.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad + 14.0f,
                           .y = cy + 12.0f + sy,
                           .maxWidth = bw - 28.0f,
                           .visible = true});
      fCertPathText.setText("Database path: " + state.nss_db_path);
      fCertPathText.setColour(p.text);
      fCertPathText.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad + 14.0f,
                           .y = cy + 38.0f + sy,
                           .maxWidth = bw - 28.0f,
                           .visible = true});
      fCertEnvText.setText(
          state.prefs.isolate_nss_certdb
              ? "Environment: PB_PROFILE_NSS_DIR + XDG_DATA_HOME pinned to profile"
              : "Environment: Unpinned (Chromium uses host $HOME/.pki/nssdb)");
      fCertEnvText.setColour(p.text_muted);
      fCertEnvText.apply({.anchor = scene::anchor::kTopLeft,
                          .x = pad + 14.0f,
                          .y = cy + 62.0f + sy,
                          .maxWidth = bw - 28.0f,
                          .visible = true});
      cy += 106.0f;

      fCertNoteText.setColour(p.text_muted);
      fCertNoteText.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad,
                           .y = cy + sy,
                           .maxWidth = bw,
                           .visible = true});
      cy += 28.0f;
    }

    // ---- 8. Image Format & Extension Blocking SubDialog ----
    if (dlg == prefs_dialog::perm_images) {
      fImgDesc.setColour(p.text_dim);
      fImgDesc.apply({.anchor = scene::anchor::kTopLeft,
                      .x = pad,
                      .y = cy + sy,
                      .maxWidth = bw,
                      .visible = true});
      cy += 26.0f;

      fImgAllOpt.configure(
          sink, p, dark, "Block all images on all websites",
          "Enables Chromium content setting and cancels all image and data:image requests.",
          state.draft_image_block_all, toggle_draft_image_opt{0}, pad, cy + sy,
          bw);
      cy += 48.0f;

      fImgFormatsLbl.setColour(p.text);
      fImgFormatsLbl.apply({.anchor = scene::anchor::kTopLeft,
                            .x = pad,
                            .y = cy + sy,
                            .visible = true});
      cy += 24.0f;

      const float col_w = std::max(120.0f, (bw - 12.0f) * 0.5f);
      const float col2_x = pad + col_w + 12.0f;
      fImgWebpOpt.configure(sink, p, dark, "WebP (.webp, image/webp)", "",
                            state.draft_image_block_webp,
                            toggle_draft_image_opt{1}, pad, cy + sy, col_w);
      fImgAvifOpt.configure(sink, p, dark, "AVIF (.avif, image/avif)", "",
                            state.draft_image_block_avif,
                            toggle_draft_image_opt{2}, col2_x, cy + sy, col_w);
      cy += 30.0f;

      fImgGifOpt.configure(sink, p, dark, "GIF (.gif, image/gif)", "",
                           state.draft_image_block_gif,
                           toggle_draft_image_opt{3}, pad, cy + sy, col_w);
      fImgSvgOpt.configure(sink, p, dark, "SVG (.svg/.svgz, image/svg+xml)", "",
                           state.draft_image_block_svg,
                           toggle_draft_image_opt{4}, col2_x, cy + sy, col_w);
      cy += 30.0f;

      fImgPngOpt.configure(sink, p, dark, "PNG / APNG (.png, image/png)", "",
                           state.draft_image_block_png,
                           toggle_draft_image_opt{5}, pad, cy + sy, col_w);
      fImgJpegOpt.configure(sink, p, dark, "JPEG (.jpg, .jpeg, .jfif)", "",
                            state.draft_image_block_jpeg,
                            toggle_draft_image_opt{6}, col2_x, cy + sy, col_w);
      cy += 30.0f;

      fImgBmpIcoOpt.configure(sink, p, dark, "BMP / ICO (.bmp, .ico, .cur)", "",
                              state.draft_image_block_bmp_ico,
                              toggle_draft_image_opt{7}, pad, cy + sy, bw);
      cy += 36.0f;

      fImgDiv.setColour(p.chrome_separator);
      fImgDiv.apply({.anchor = scene::anchor::kTopLeft,
                     .x = pad,
                     .y = cy + sy,
                     .width = bw,
                     .height = 1.0f,
                     .relativeSize = scene::axes::kNone,
                     .visible = true});
      cy += 12.0f;

      fImgCustomLbl.setColour(p.text);
      fImgCustomLbl.apply({.anchor = scene::anchor::kTopLeft,
                           .x = pad,
                           .y = cy + sy,
                           .maxWidth = bw,
                           .visible = true});
      cy += 20.0f;
      place_input(fImgCustomBox, fImgCustomInput, pad, cy, bw, true);
      cy += 32.0f;

      fImgCustomHint.setColour(p.text_muted);
      fImgCustomHint.apply({.anchor = scene::anchor::kTopLeft,
                            .x = pad,
                            .y = cy + sy,
                            .maxWidth = bw,
                            .visible = true});
      cy += 24.0f;

      fImgStripAcceptOpt.configure(
          sink, p, dark,
          "Strip blocked formats from outgoing HTTP Accept header",
          "Asks CDNs (Cloudflare, Imgix, Wikipedia, Reddit) to serve an allowed fallback format instead of broken images.",
          state.draft_image_filter_strip_accept, toggle_draft_image_opt{8}, pad,
          cy + sy, bw);
      cy += 48.0f;
    }

    if (fScroll.update_extents(height, cy))
      this->markDamaged();
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    f(fConnHeading);
    f(fConnNoProxy);
    f(fConnAutoDetect);
    f(fConnSystem);
    f(fConnManual);
    f(fHttpLbl);
    f(fHttpHostBox);
    f(fHttpHostInput);
    f(fHttpPortLbl);
    f(fHttpPortBox);
    f(fHttpPortInput);
    f(fHttpsShareOpt);
    f(fHttpsLbl);
    f(fHttpsHostBox);
    f(fHttpsHostInput);
    f(fHttpsPortLbl);
    f(fHttpsPortBox);
    f(fHttpsPortInput);
    f(fSocksLbl);
    f(fSocksHostBox);
    f(fSocksHostInput);
    f(fSocksPortLbl);
    f(fSocksPortBox);
    f(fSocksPortInput);
    f(fSocksV4Rad);
    f(fSocksV5Rad);
    f(fConnPac);
    f(fPacBox);
    f(fPacInput);
    f(fPacReloadBtn);
    f(fConnDiv);
    f(fNoProxyLbl);
    f(fNoProxyBox);
    f(fNoProxyInput);
    f(fNoProxyEx1);
    f(fNoProxyEx2);
    f(fAutologinOpt);
    f(fSocksDnsOpt);

    f(fFontPropLbl);
    f(fFontPropDrop);
    f(fFontPropSzLbl);
    f(fFontPropSzDrop);
    f(fFontSerifLbl);
    f(fFontSerifDrop);
    f(fFontSansLbl);
    f(fFontSansDrop);
    f(fFontMonoLbl);
    f(fFontMonoDrop);
    f(fFontMonoSzLbl);
    f(fFontMonoSzDrop);
    f(fFontMinLbl);
    f(fFontMinDrop);
    f(fFontAllowPagesOpt);

    f(fLangDesc);
    for (auto &r : fLangPresetRads) f(r);
    f(fLangCustomLbl);
    f(fLangCustomBox);
    f(fLangCustomInput);

    f(fClearDesc);
    f(fClearCookiesOpt);
    f(fClearCacheOpt);
    f(fClearHistoryOpt);

    f(fPermDesc);
    f(fPermRad0);
    f(fPermRad1);
    f(fPermRad2);

    f(fPwDesc);
    f(fPwCryptoNote);
    f(fPwCurLbl);
    f(fPwCurBox);
    f(fPwCurInput);
    f(fPwNewLbl);
    f(fPwNewBox);
    f(fPwNewInput);
    f(fPwConfLbl);
    f(fPwConfBox);
    f(fPwConfInput);
    f(fPwErrorText);

    f(fCertDesc);
    f(fCertInfoCard);
    f(fCertModeText);
    f(fCertPathText);
    f(fCertEnvText);
    f(fCertNoteText);

    f(fImgDesc);
    f(fImgAllOpt);
    f(fImgFormatsLbl);
    f(fImgWebpOpt);
    f(fImgAvifOpt);
    f(fImgGifOpt);
    f(fImgSvgOpt);
    f(fImgPngOpt);
    f(fImgJpegOpt);
    f(fImgBmpIcoOpt);
    f(fImgDiv);
    f(fImgCustomLbl);
    f(fImgCustomBox);
    f(fImgCustomInput);
    f(fImgCustomHint);
    f(fImgStripAcceptOpt);

    f(fThumb);
  }
};

// Authentic Firefox #dialogStack modal SubDialog overlay for about:preferences.
struct ff_prefs_subdialog : scene::Node {
  click_catcher fBackdrop{};
  dialog_surface fDialogBg{};
  nodes::Text fTitle{"", 15.5f, 0u, true};
  chrome_button fCloseBtn{icons::close_small()};
  nodes::Box<> fHeaderSep{0u};
  ff_subdialog_body fBody{};
  nodes::Box<> fFooterSep{0u};
  text_pill_button fCancelBtn{};
  callback_pill_button fPrimaryBtn{};

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, float width, float height) {
    const prefs_dialog dlg = state.active_prefs_dialog;
    const bool open = (dlg != prefs_dialog::none);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = 0.0f,
                 .y = 0.0f,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .visible = open});
    if (!open)
      return;

    const bool dark = (state.scheme == color_scheme::dark);
    fBackdrop.configure(sink, close_prefs_dialog{}, 0.0f, 0.0f, width, height,
                        true, dark ? 0x94000000u : 0x5A000000u);

    std::string title = "Settings";
    std::string primary_lbl = "OK";
    float desired_w = 500.0f;
    float desired_h = 340.0f;
    switch (dlg) {
    case prefs_dialog::connection:
      title = "Connection Settings";
      primary_lbl = "OK";
      desired_w = 608.0f;
      desired_h = 640.0f;
      break;
    case prefs_dialog::fonts:
      title = "Fonts";
      primary_lbl = "OK";
      desired_w = 572.0f;
      desired_h = 374.0f;
      break;
    case prefs_dialog::languages:
      title = "Webpage Language Settings";
      primary_lbl = "OK";
      desired_w = 520.0f;
      desired_h = 418.0f;
      break;
    case prefs_dialog::clear_data:
      title = "Clear Data";
      primary_lbl = "Clear";
      desired_w = 528.0f;
      desired_h = 324.0f;
      break;
    case prefs_dialog::primary_password:
      if (state.vault_dialog_mode == 0) {
        title = "Set Primary Password";
        primary_lbl = "OK";
        desired_w = 520.0f;
        desired_h = 336.0f;
      } else if (state.vault_dialog_mode == 1) {
        title = "Change Primary Password";
        primary_lbl = "OK";
        desired_w = 520.0f;
        desired_h = 392.0f;
      } else if (state.vault_dialog_mode == 2) {
        title = "Remove Primary Password";
        primary_lbl = "Remove";
        desired_w = 520.0f;
        desired_h = 278.0f;
      } else {
        title = "Unlock Primary Password Vault";
        primary_lbl = "Unlock";
        desired_w = 520.0f;
        desired_h = 278.0f;
      }
      break;
    case prefs_dialog::certificates:
      title = "Certificate Manager";
      primary_lbl = "OK";
      desired_w = 560.0f;
      desired_h = 292.0f;
      break;
    case prefs_dialog::perm_location:
      title = "Settings — Location Permissions";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_camera:
      title = "Settings — Camera Permissions";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_microphone:
      title = "Settings — Microphone Permissions";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_notifications:
      title = "Settings — Notification Permissions";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_autoplay:
      title = "Settings — Autoplay";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_clipboard:
      title = "Settings — Clipboard Permissions";
      primary_lbl = "Save Changes";
      desired_w = 520.0f;
      desired_h = 316.0f;
      break;
    case prefs_dialog::perm_images:
      title = "Settings — Image Format & Extension Blocking";
      primary_lbl = "Save Changes";
      desired_w = 576.0f;
      desired_h = 520.0f;
      break;
    default:
      break;
    }

    const float dw = std::min(desired_w, std::max(300.0f, width - 48.0f));
    const float dh = std::min(desired_h, std::max(260.0f, height - 36.0f));
    const float dx = std::round((width - dw) * 0.5f);
    const float dy = std::round((height - dh) * 0.5f);
    const float header_h = 46.0f;
    const float footer_h = 54.0f;

    fDialogBg.apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = dx,
         .y = dy,
         .width = dw,
         .height = dh,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = 8.0f,
         .background = dark ? 0xFF2B2A33u : 0xFFFFFFFFu,
         .border = scene::Border{.colour = dark ? 0xFF5B5B66u : 0xFFCECED6u,
                                 .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x7A000000u, .offsetY = 8.0f},
         .visible = true});

    fTitle.setText(std::move(title));
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = dx + 20.0f,
                  .y = dy + 14.0f,
                  .maxWidth = dw - 64.0f,
                  .visible = true});
    fCloseBtn.configure(sink, close_prefs_dialog{}, dx + dw - 38.0f, dy + 9.0f,
                        28.0f, 28.0f, 4.0f, 11.0f, 0u, ff_btn_hover(dark),
                        p.icon_dim, true, true);
    fHeaderSep.setColour(p.chrome_separator);
    fHeaderSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = dx + 1.0f,
                      .y = dy + header_h,
                      .width = dw - 2.0f,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});

    const float body_h = std::max(80.0f, dh - header_h - footer_h - 2.0f);
    fBody.configure(sink, state, p, dx + 1.0f, dy + header_h + 1.0f, dw - 2.0f,
                    body_h);

    const float foot_y = dy + dh - footer_h;
    fFooterSep.setColour(p.chrome_separator);
    fFooterSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = dx + 1.0f,
                      .y = foot_y,
                      .width = dw - 2.0f,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});

    const float btn_y = foot_y + 12.0f;
    const float prim_w =
        std::max(84.0f, measure_ui_text(primary_lbl, 13.0f) + 32.0f);
    const float cancel_w = 88.0f;
    const float prim_x = dx + dw - 18.0f - prim_w;
    const float cancel_x = prim_x - 10.0f - cancel_w;

    fCancelBtn.configure(
        sink, close_prefs_dialog{}, "Cancel", 13.0f, cancel_x, btn_y, cancel_w,
        32.0f, 4.0f, ff_btn_bg(dark), ff_btn_hover(dark), p.text,
        scene::Border{.colour = ff_input_border(dark), .width = 1.0f}, true);

    std::function<void()> on_primary;
    if (dlg == prefs_dialog::connection) {
      const int d_mode = state.draft_proxy_mode;
      const bool d_share = state.draft_proxy_https_sharing;
      const int d_sver = state.draft_proxy_socks_version;
      const bool d_auto = state.draft_proxy_autologin;
      const bool d_rdns = state.draft_proxy_socks_remote_dns;
      on_primary = [this, sink, d_mode, d_share, d_sver, d_auto, d_rdns]() {
        if (sink)
          sink->ask(fBody.build_connection_commit(d_mode, d_share, d_sver,
                                                  d_auto, d_rdns, true));
      };
    } else if (dlg == prefs_dialog::fonts) {
      on_primary = [sink]() {
        if (sink)
          sink->ask(close_prefs_dialog{});
      };
    } else if (dlg == prefs_dialog::languages) {
      on_primary = [this, sink]() {
        if (sink)
          sink->ask(commit_languages{fBody.current_languages_text()});
      };
    } else if (dlg == prefs_dialog::clear_data) {
      on_primary = [sink]() {
        if (sink)
          sink->ask(commit_clear_data{});
      };
    } else if (dlg == prefs_dialog::primary_password) {
      const int vmode = state.vault_dialog_mode;
      on_primary = [this, sink, vmode]() {
        if (sink)
          sink->ask(fBody.build_primary_password_commit(vmode));
      };
    } else if (dlg == prefs_dialog::certificates) {
      on_primary = [sink]() {
        if (sink)
          sink->ask(close_prefs_dialog{});
      };
    } else if (dlg == prefs_dialog::perm_images) {
      on_primary = [this, sink]() {
        if (sink)
          sink->ask(commit_image_blocking{fBody.current_image_extensions_text()});
      };
    } else {
      on_primary = [sink]() {
        if (sink)
          sink->ask(commit_permission_dialog{});
      };
    }

    fPrimaryBtn.configure(
        std::move(on_primary), std::move(primary_lbl), 13.0f, prim_x, btn_y,
        prim_w, 32.0f, 4.0f, p.accent, p.accent, ff_primary_fg(dark),
        std::nullopt, true);
  }

  void forEachChild(auto &&f) {
    f(fBackdrop);
    f(fDialogBg);
    f(fTitle);
    f(fCloseBtn);
    f(fHeaderSep);
    f(fBody);
    f(fFooterSep);
    f(fCancelBtn);
    f(fPrimaryBtn);
  }
};

// Native skiff internal pages container: about:newtab, classic 1:1 Firefox
// about:preferences (with sticky Find in Settings bar & modal SubDialogs), and about:config.
struct about_page_node : scene::Node {
  nodes::Box<> fBg{0u};
  about_nav_rail fNavRail{};
  nodes::Box<> fNavSep{0u};
  nodes::Box<> fStickyBar{0u};
  bordered_box fFindBox{};
  nodes::Icon fFindIcon{icons::search_glass(), 0u};
  widgets::TextArea<noop_submit> fFindInput{
      widgets::Theme{}, "Find in Settings", noop_submit{}};
  std::uint64_t fLastSectionRev = 0;
  about_scroll_body fBody{};
  ff_prefs_subdialog fSubDialog{};

  about_page_node() { fFindInput.setSingleLine(true); }

  void configure(
      requests *sink, const browser_state &state, const chrome_palette &p,
      const chrome_metrics &m, std::string_view url, float x, float y,
      float width, float height,
      const std::unordered_map<std::string, cached_favicon> *ext_icons =
          nullptr) {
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
    const bool is_addons = (url == "about:addons");
    const bool is_privacy_dash = (url == "about:privacy");
    const bool is_cert_view = (url == "about:certificate");
    const bool is_prefs =
        !is_newtab && !is_config && !is_addons && !is_privacy_dash &&
        !is_cert_view;
    const bool dark = (state.scheme == color_scheme::dark);

    fBg.setColour(p.viewport_bg);
    fBg.apply({.anchor = scene::anchor::kTopLeft,
               .x = 0.0f,
               .y = 0.0f,
               .width = width,
               .height = height,
               .relativeSize = scene::axes::kNone,
               .visible = true});

    const float nav_w = is_newtab ? 0.0f : std::min(240.0f, width * 0.25f);
    if (state.prefs_section_rev != fLastSectionRev) {
      fLastSectionRev = state.prefs_section_rev;
      if (!fFindInput.plainText().empty())
        fFindInput.setText("");
    }
    const std::string find_q = is_prefs ? fFindInput.plainText() : std::string{};
    fNavRail.configure(sink, p, state.prefs_section, is_config, is_addons,
                       !find_q.empty(), 0.0f, 0.0f, nav_w, height, !is_newtab);
    fNavSep.setColour(p.chrome_separator);
    fNavSep.apply({.anchor = scene::anchor::kTopLeft,
                   .x = nav_w - 1.0f,
                   .y = 0.0f,
                   .width = 1.0f,
                   .height = height,
                   .relativeSize = scene::axes::kNone,
                   .visible = !is_newtab});

    const float right_w = std::max(120.0f, width - nav_w);
    const float sticky_h = is_prefs ? 58.0f : 0.0f;
    if (is_prefs) {
      fStickyBar.setColour(p.viewport_bg);
      fStickyBar.apply({.anchor = scene::anchor::kTopLeft,
                        .x = nav_w,
                        .y = 0.0f,
                        .width = right_w,
                        .height = sticky_h,
                        .relativeSize = scene::axes::kNone,
                        .visible = true});
      const float col_w =
          std::min(680.0f, std::max(260.0f, right_w - 78.0f));
      const float fb_w = std::min(300.0f, col_w);
      const float fb_x = nav_w + 32.0f + col_w - fb_w;
      const float fb_y = 16.0f;
      const float fb_h = 32.0f;
      fFindBox.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = fb_x,
           .y = fb_y,
           .width = fb_w,
           .height = fb_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 4.0f,
           .background = ff_input_bg(dark),
           .border = scene::Border{.colour = ff_input_border(dark),
                                   .width = 1.0f},
           .visible = true});
      fFindIcon.setColour(p.icon_dim);
      fFindIcon.apply({.anchor = scene::anchor::kTopLeft,
                       .origin = scene::anchor::kCentre,
                       .x = fb_x + 15.0f,
                       .y = fb_y + fb_h * 0.5f,
                       .width = 13.5f,
                       .height = 13.5f,
                       .relativeSize = scene::axes::kNone,
                       .visible = true});
      widgets::Theme f_th{};
      f_th.fSurface = ff_input_bg(dark);
      f_th.fText = p.text;
      f_th.fTextDim = p.text_dim;
      f_th.fTextFaint = p.text_muted;
      f_th.fAccent = p.accent;
      f_th.fCorner = 0.0f;
      f_th.fFontSize = 13.0f;
      f_th.fPaddingX = 6.0f;
      fFindInput.setTheme(f_th);
      fFindInput.setFontSize(13.0f);
      fFindInput.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = fb_x + 26.0f,
           .y = textarea_top_for_center(fb_y + fb_h * 0.5f, 13.0f),
           .width = fb_w - 34.0f,
           .relativeSize = scene::axes::kNone,
           .background = 0u,
           .visible = true});
    } else {
      fStickyBar.apply({.visible = false});
      fFindBox.apply({.visible = false});
      fFindIcon.apply({.visible = false});
      fFindInput.apply({.visible = false});
    }

    fBody.configure(sink, state, p, m, url, find_q, nav_w, sticky_h, right_w,
                    std::max(80.0f, height - sticky_h), ext_icons);
    fSubDialog.configure(sink, state, p, width, height);
  }

  void forEachChild(auto &&f) {
    f(fBg);
    f(fNavRail);
    f(fNavSep);
    f(fBody);
    f(fStickyBar);
    f(fFindBox);
    f(fFindIcon);
    f(fFindInput);
    f(fSubDialog);
  }
};

// ---- Scrollable Firefox Sidebars & Popup Overlays --------------------------

struct scrollable_vert_tabs : scene::Node {
  scroll_controller fScroll{};
  std::vector<std::unique_ptr<vertical_tab_node>> fVertTabs;
  nodes::Box<> fPinSep{0u};
  text_pill_button fNewTabBtn{};
  chrome_button fNewTabIconBtn{icons::plus()};
  nodes::Box<> fThumb{0u};

  scrollable_vert_tabs() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  template <class FavFn>
  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m,
                 FavFn &&favicon_of, float x, float y, float width,
                 float height, bool visible) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = visible});
    const std::size_t tab_count = state.tabs.size();
    while (fVertTabs.size() < tab_count)
      fVertTabs.push_back(std::make_unique<vertical_tab_node>());
    if (!visible) {
      fScroll.reset();
      for (auto &vt : fVertTabs)
        vt->hide();
      fPinSep.apply({.visible = false});
      fNewTabBtn.apply({.visible = false});
      fNewTabIconBtn.apply({.visible = false});
      fThumb.apply({.visible = false});
      return;
    }

    const float sy = -fScroll.offset;
    float vy = 8.0f;
    float px = 7.0f;
    bool any_pinned = false;
    for (std::size_t i = 0; i < tab_count; ++i) {
      const tab &one = state.tabs[i];
      if (!one.pinned)
        continue;
      any_pinned = true;
      const bool selected = (one.id == state.active_tab);
      const float tile = 36.0f;
      if (state.sidebar_expanded && px + tile > width - 10.0f) {
        px = 7.0f;
        vy += tile + 4.0f;
      }
      fVertTabs[i]->configure(sink, p, m, one, favicon_of(one.id), selected,
                              state.sidebar_expanded, true, px, vy + sy, tile,
                              tile);
      if (state.sidebar_expanded)
        px += tile + 6.0f;
      else
        vy += tile + 4.0f;
    }
    if (any_pinned) {
      if (state.sidebar_expanded)
        vy += 40.0f;
      fPinSep.setColour(p.popup_separator);
      fPinSep.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 10.0f,
                     .y = vy + 2.0f + sy,
                     .width = std::max(10.0f, width - 20.0f),
                     .height = 1.0f,
                     .relativeSize = scene::axes::kNone,
                     .visible = true});
      vy += 9.0f;
    } else {
      fPinSep.apply({.visible = false});
    }

    const float row_h = 34.0f;
    const float row_w =
        std::max(30.0f, width - (fScroll.max_offset > 0.5f ? 23.0f : 14.0f));
    for (std::size_t i = 0; i < tab_count; ++i) {
      const tab &one = state.tabs[i];
      if (one.pinned)
        continue;
      const bool selected = (one.id == state.active_tab);
      fVertTabs[i]->configure(sink, p, m, one, favicon_of(one.id), selected,
                              state.sidebar_expanded, false, 7.0f, vy + sy,
                              row_w, row_h);
      vy += row_h + 3.0f;
    }
    for (std::size_t i = tab_count; i < fVertTabs.size(); ++i)
      fVertTabs[i]->hide();

    if (state.sidebar_expanded) {
      fNewTabBtn.configure(sink, new_tab{}, "+  New tab", 12.5f, 7.0f,
                           vy + 4.0f + sy, row_w, 32.0f, m.button_radius, 0u,
                           p.tab_hover_bg, p.text_dim, std::nullopt, true);
      fNewTabIconBtn.apply({.visible = false});
    } else {
      fNewTabBtn.apply({.visible = false});
      fNewTabIconBtn.configure(sink, new_tab{}, 9.0f, vy + 4.0f + sy, 32.0f,
                               32.0f, m.button_radius, 13.5f, 0u,
                               p.tab_hover_bg, p.icon_dim, true, true);
    }
    const float total_h = vy + 44.0f;
    fScroll.update_extents(height, total_h);
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    f(fPinSep);
    for (auto &vt : fVertTabs)
      f(*vt);
    f(fNewTabBtn);
    f(fNewTabIconBtn);
    f(fThumb);
  }
};

struct scrollable_sidebar_panel : scene::Node {
  scroll_controller fScroll{};
  sidebar_panel fLastPanel = sidebar_panel::none;
  std::vector<std::unique_ptr<sidebar_list_row>> fRows;
  nodes::Box<> fThumb{0u};

  scrollable_sidebar_panel() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m, float x,
                 float y, float width, float height, bool visible) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = 0u,
                 .visible = visible});
    if (!visible) {
      fScroll.reset();
      for (auto &row : fRows)
        row->hide();
      fThumb.apply({.visible = false});
      return;
    }
    if (state.active_sidebar_panel != fLastPanel) {
      fLastPanel = state.active_sidebar_panel;
      fScroll.reset();
    }

    const std::size_t kMaxRows = 64;
    const std::size_t want =
        state.active_sidebar_panel == sidebar_panel::bookmarks
            ? std::min(state.bookmarks.size(), kMaxRows)
            : std::min(state.history_log.size(), kMaxRows);
    while (fRows.size() < want)
      fRows.push_back(std::make_unique<sidebar_list_row>());

    const float sy = -fScroll.offset;
    const float row_w =
        std::max(40.0f, width - (fScroll.max_offset > 0.5f ? 24.0f : 16.0f));
    float ry = 6.0f;
    for (std::size_t i = 0; i < want; ++i) {
      if (state.active_sidebar_panel == sidebar_panel::bookmarks) {
        fRows[i]->configure(sink, p, m, state.bookmarks[i].title,
                            state.bookmarks[i].url, 8.0f, ry + sy, row_w,
                            38.0f);
      } else {
        fRows[i]->configure(sink, p, m, state.history_log[i].title,
                            state.history_log[i].url, 8.0f, ry + sy, row_w,
                            38.0f);
      }
      ry += 40.0f;
    }
    for (std::size_t i = want; i < fRows.size(); ++i)
      fRows[i]->hide();

    fScroll.update_extents(height, ry + 8.0f);
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    for (auto &row : fRows)
      f(*row);
    f(fThumb);
  }
};

struct scrollable_identity_popup : scene::Node {
  scroll_controller fScroll{};
  nodes::Text fHost{"", 14.0f, 0u, true};
  nodes::Text fStatus{"", 12.5f, 0u, false};
  nodes::Box<> fSep1{0u};
  nodes::Text fProtTitle{"Enhanced Tracking Protection", 12.5f, 0u, true};
  text_pill_button fEtpBadge{};
  nodes::Text fBlockedStats{"", 12.0f, 0u, true};
  nodes::Text fProtLine1{"", 11.5f, 0u, false};
  nodes::Text fProtLine2{"", 11.5f, 0u, false};
  nodes::Text fLibreJsLine{"", 11.5f, 0u, false};
  nodes::Box<> fSep2{0u};
  nodes::Text fSiteShieldsTitle{"Per-Site Hardening Shields", 12.0f, 0u, true};
  menu_row fSiteJitRow{};
  menu_row fSiteWebglRow{};
  menu_row fSiteMatrixRow{};
  menu_row fSiteLibreJsRow{};
  nodes::Box<> fSep3{0u};
  nodes::Text fProfileLine{"", 11.5f, 0u, false};
  menu_row fCertRow{};
  menu_row fPrivDashRow{};
  menu_row fClearCookiesRow{};
  menu_row fSettingsRow{};
  nodes::Box<> fThumb{0u};

  scrollable_identity_popup() {
    this->fState.fMasking = true;
    fHost.setElided(true);
    fBlockedStats.setElided(true);
    fProtLine1.setElided(true);
    fProtLine2.setElided(true);
    fProfileLine.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
      return;
    }
    if constexpr (std::same_as<Phase, scene::phase::target>)
      reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state, const tab *active,
                 const chrome_palette &p, const chrome_metrics &m,
                 bool internal_view, float x, float y, float max_h,
                 bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
    const float iw = 368.0f;
    constexpr float kContentH = 516.0f;
    const float ih = std::min(kContentH, std::max(140.0f, max_h));
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = iw,
         .height = ih,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.popup_radius,
         .background = p.popup_bg,
         .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
         .visible = true});
    fScroll.update_extents(ih, kContentH);
    const float sy = -fScroll.offset;
    const std::string active_url = active ? active->url : std::string{};
    const url_parts parts = split_url_domain(active_url);
    const std::string host_str =
        internal_view
            ? "Progressive Browser"
            : (parts.host.empty() ? active_url : std::string(parts.host));

    fHost.setText(host_str);
    fHost.setColour(p.text);
    fHost.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 16.0f,
                 .y = 14.0f + sy,
                 .maxWidth = iw - 36.0f,
                 .visible = true});
    fStatus.setText(
        internal_view
            ? "Internal native browser page (skiff / C++26)"
            : (active && active->secure ? "Connection secure (HTTPS)"
                                        : "Connection not secure (HTTP)"));
    fStatus.setColour(active && active->secure ? p.accent : p.text_muted);
    fStatus.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 16.0f,
                   .y = 36.0f + sy,
                   .maxWidth = iw - 36.0f,
                   .visible = true});
    fSep1.setColour(p.popup_separator);
    fSep1.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = 62.0f + sy,
                 .width = iw - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fProtTitle.setColour(p.text);
    fProtTitle.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 16.0f,
                      .y = 74.0f + sy,
                      .visible = true});
    const int next_etp = (state.prefs.tracking_protection + 1) % 3;
    fEtpBadge.configure(
        sink, set_tracking_protection{next_etp},
        std::string(tracking_level_name(state.prefs.tracking_protection)),
        11.5f, iw - 92.0f, 69.0f + sy, 76.0f, 24.0f, m.button_radius,
        state.prefs.tracking_protection > 0 ? p.button_checked_bg
                                            : p.button_hover_bg,
        p.popup_hover,
        state.prefs.tracking_protection > 0 ? p.accent : p.text_muted,
        std::nullopt, true);

    const int bt = active ? active->blocked_trackers : 0;
    const int bi = active ? active->blocked_images : 0;
    const int bp = active ? active->blocked_popups : 0;
    const int hu = active ? active->https_upgrades : 0;
    fBlockedStats.setText("Blocked: " + std::to_string(bt) +
                          " trackers  |  " + std::to_string(bi) +
                          " images  |  " + std::to_string(bp) +
                          " popups  |  " + std::to_string(hu) + " HTTPS");
    fBlockedStats.setColour(p.accent);
    fBlockedStats.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 16.0f,
                         .y = 100.0f + sy,
                         .maxWidth = iw - 36.0f,
                         .visible = true});
    fProtLine1.setText(
        std::string("HTTPS-Only: ") + (state.prefs.https_only ? "On" : "Off") +
        "  |  DNT: " + (state.prefs.send_dnt ? "On" : "Off") +
        "  |  Sec-GPC: " + (state.prefs.send_gpc ? "On" : "Off"));
    fProtLine1.setColour(p.text_dim);
    fProtLine1.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 16.0f,
                      .y = 122.0f + sy,
                      .maxWidth = iw - 36.0f,
                      .visible = true});
    fProtLine2.setText(
        std::string("3P Cookies: ") +
        (state.prefs.block_third_party_cookies ? "Blocked" : "Allowed") +
        "  |  <a ping>: " +
        (state.prefs.block_hyperlink_auditing ? "Blocked" : "Allowed"));
    fProtLine2.setColour(p.text_dim);
    fProtLine2.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 16.0f,
                      .y = 142.0f + sy,
                      .maxWidth = iw - 36.0f,
                      .visible = true});
    const int lf = active ? active->librejs_free_scripts : 0;
    const int lb = active ? active->librejs_blocked_scripts : 0;
    fLibreJsLine.setText(
        "LibreJS: " + std::string(librejs_mode_name(state.prefs.librejs_mode)) +
        "  |  Free: " + std::to_string(lf) +
        "  |  Non-free: " + std::to_string(lb));
    fLibreJsLine.setColour(lb > 0 ? p.privacy_warn : p.privacy_safe);
    fLibreJsLine.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 16.0f,
                        .y = 162.0f + sy,
                        .maxWidth = iw - 36.0f,
                        .visible = true});
    fSep2.setColour(p.popup_separator);
    fSep2.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = 186.0f + sy,
                 .width = iw - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    const float id_rw = iw - (fScroll.max_offset > 0.5f ? 22.0f : 12.0f);
    const std::string site_host =
        (!internal_view && !parts.host.empty()) ? std::string(parts.host)
                                                : std::string{};
    const bool jit_ok = !state.prefs.jit_default_disabled ||
                        host_in_csv_list(state.prefs.jit_allowlist, site_host);
    const bool wgl_ok = !state.prefs.webgl_default_disabled ||
                        host_in_csv_list(state.prefs.webgl_allowlist, site_host);
    const bool mtx_trusted =
        !state.prefs.matrix_firewall_enabled ||
        host_in_csv_list(state.prefs.matrix_allowlist, site_host);
    fSiteShieldsTitle.setColour(p.text);
    fSiteShieldsTitle.apply({.anchor = scene::anchor::kTopLeft,
                             .x = 16.0f,
                             .y = 194.0f + sy,
                             .visible = true});
    fSiteJitRow.configure(
        sink, p, m,
        "V8 JIT: " + std::string(jit_ok ? "Allowed" : "Hardened Off"),
        site_host.empty() ? "" : "Toggle",
        toggle_site_override{0, site_host}, 6.0f, 214.0f + sy, id_rw, 30.0f,
        !jit_ok, !site_host.empty());
    fSiteWebglRow.configure(
        sink, p, m,
        "WebGL: " + std::string(wgl_ok ? "Allowed" : "Blocked"),
        site_host.empty() ? "" : "Toggle",
        toggle_site_override{1, site_host}, 6.0f, 245.0f + sy, id_rw, 30.0f,
        !wgl_ok, !site_host.empty());
    fSiteMatrixRow.configure(
        sink, p, m,
        "Matrix 3P: " + std::string(mtx_trusted ? "Trusted" : "Filtered"),
        site_host.empty() ? "" : "Toggle",
        toggle_site_override{2, site_host}, 6.0f, 276.0f + sy, id_rw, 30.0f,
        !mtx_trusted, !site_host.empty());
    fSiteLibreJsRow.configure(
        sink, p, m,
        "GNU LibreJS: " +
            std::string(librejs_mode_name(state.prefs.librejs_mode)),
        "Cycle", cycle_librejs_mode{}, 6.0f, 307.0f + sy, id_rw, 30.0f,
        state.prefs.librejs_mode >= 2);
    fSep3.setColour(p.popup_separator);
    fSep3.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = 342.0f + sy,
                 .width = iw - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    const std::string engine_tag =
        !state.engine_has_js
            ? (" | Zero-JS (" + state.engine_id + ")")
            : (state.engine_jitless
                   ? (" | Hardened No-JIT (" + state.engine_id + ")")
                   : "");
    fProfileLine.setText(
        (state.ephemeral_mode
             ? "Profile: Ephemeral RAM-only"
             : (state.engine_persistent ? "Profile: Persistent on disk"
                                        : "Profile: Prefs on disk, RAM cache")) +
        engine_tag);
    fProfileLine.setColour(p.text_muted);
    fProfileLine.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 16.0f,
                        .y = 350.0f + sy,
                        .maxWidth = iw - 36.0f,
                        .visible = true});
    fCertRow.configure(sink, p, m, "View TLS Certificate...", "Ctrl+Shift+I",
                       open_about_certificate{}, 6.0f, 372.0f + sy, id_rw, 32.0f);
    fPrivDashRow.configure(sink, p, m, "Privacy Dashboard (about:privacy)",
                           "Ctrl+Shift+P", open_about_privacy{}, 6.0f,
                           406.0f + sy, id_rw, 32.0f);
    fClearCookiesRow.configure(sink, p, m, "Clear Cookies & Site Data", "",
                               clear_cookies{"all"}, 6.0f, 440.0f + sy, id_rw,
                               32.0f);
    fSettingsRow.configure(sink, p, m, "Privacy & Security Settings...", "",
                           set_prefs_section{"privacy"}, 6.0f, 474.0f + sy,
                           id_rw, 32.0f);
    fScroll.configure_thumb(fThumb, p.text_muted, iw, true);
  }

  void forEachChild(auto &&f) {
    f(fHost);
    f(fStatus);
    f(fSep1);
    f(fProtTitle);
    f(fEtpBadge);
    f(fBlockedStats);
    f(fProtLine1);
    f(fProtLine2);
    f(fLibreJsLine);
    f(fSep2);
    f(fSiteShieldsTitle);
    f(fSiteJitRow);
    f(fSiteWebglRow);
    f(fSiteMatrixRow);
    f(fSiteLibreJsRow);
    f(fSep3);
    f(fProfileLine);
    f(fCertRow);
    f(fPrivDashRow);
    f(fClearCookiesRow);
    f(fSettingsRow);
    f(fThumb);
  }
};

struct scrollable_downloads_popup : scene::Node {
  scroll_controller fScroll{};
  nodes::Text fHeader{"Downloads", 14.0f, 0u, true};
  nodes::Text fDirHint{"", 11.5f, 0u, false};
  nodes::Box<> fSep{0u};
  nodes::Text fEmptyTitle{"No downloads yet", 13.0f, 0u, true};
  nodes::Text fEmptyHint{"", 11.5f, 0u, false};
  std::array<download_row, 16> fRows{};
  nodes::Box<> fThumb{0u};

  scrollable_downloads_popup() {
    this->fState.fMasking = true;
    fDirHint.setElided(true);
    fEmptyHint.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 44.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
      return;
    }
    if constexpr (std::same_as<Phase, scene::phase::target>)
      reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(const browser_state &state, const chrome_palette &p,
                 const chrome_metrics &m, float x, float y, float max_h,
                 bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
    const float dw = 360.0f;
    const std::size_t show_n =
        std::min<std::size_t>(state.downloads.size(), fRows.size());
    const float content_h =
        show_n == 0 ? 126.0f : (56.0f + static_cast<float>(show_n) * 54.0f);
    const float dh = std::min(content_h, std::max(126.0f, max_h));
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = dw,
         .height = dh,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.popup_radius,
         .background = p.popup_bg,
         .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
         .visible = true});
    fScroll.update_extents(dh, content_h);
    const float sy = -fScroll.offset;

    fHeader.setColour(p.text);
    fHeader.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 16.0f,
                   .y = 13.0f + sy,
                   .visible = true});
    fDirHint.setText(state.prefs.downloads_dir);
    fDirHint.setColour(p.text_muted);
    fDirHint.apply({.anchor = scene::anchor::kTopLeft,
                    .x = dw - 140.0f,
                    .y = 15.0f + sy,
                    .maxWidth = 124.0f,
                    .visible = true});
    fSep.setColour(p.popup_separator);
    fSep.apply({.anchor = scene::anchor::kTopLeft,
                .x = 1.0f,
                .y = 42.0f + sy,
                .width = dw - 2.0f,
                .height = 1.0f,
                .relativeSize = scene::axes::kNone,
                .visible = true});

    if (show_n == 0) {
      fEmptyTitle.setColour(p.text);
      fEmptyTitle.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 16.0f,
                         .y = 58.0f + sy,
                         .visible = true});
      fEmptyHint.setText("Downloads are saved to " + state.prefs.downloads_dir);
      fEmptyHint.setColour(p.text_muted);
      fEmptyHint.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 16.0f,
                        .y = 82.0f + sy,
                        .maxWidth = dw - 32.0f,
                        .visible = true});
      for (auto &row : fRows)
        row.hide();
    } else {
      fEmptyTitle.apply({.visible = false});
      fEmptyHint.apply({.visible = false});
      const float row_w = dw - (fScroll.max_offset > 0.5f ? 26.0f : 20.0f);
      for (std::size_t i = 0; i < fRows.size(); ++i) {
        if (i < show_n) {
          fRows[i].configure(p, m, state.downloads[i], 10.0f,
                             50.0f + static_cast<float>(i) * 54.0f + sy, row_w,
                             48.0f);
        } else {
          fRows[i].hide();
        }
      }
    }
    fScroll.configure_thumb(fThumb, p.text_muted, dw, true);
  }

  void forEachChild(auto &&f) {
    f(fHeader);
    f(fDirHint);
    f(fSep);
    f(fEmptyTitle);
    f(fEmptyHint);
    for (auto &row : fRows)
      f(row);
    f(fThumb);
  }
};

struct scrollable_megabar_popup : scene::Node {
  scroll_controller fScroll{};
  std::array<megabar_row, 10> fRows{};
  nodes::Box<> fThumb{0u};

  scrollable_megabar_popup() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 42.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
      return;
    }
    if constexpr (std::same_as<Phase, scene::phase::target>)
      reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m,
                 const std::string &typed, const std::string &active_url,
                 float x, float y, float width, float max_h, bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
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
    items.reserve(fRows.size());

    if (!typed.empty()) {
      if (const auto sc = parse_search_shortcut(typed)) {
        items.push_back(
            {icons::search_glass(), p.accent, std::string(sc->query),
             "Search with " + std::string(search_engine_name(sc->engine)),
             "Shortcut", navigate{typed}});
      } else {
        const bool is_url = typed.find("://") != std::string::npos ||
                            typed.find('.') != std::string::npos ||
                            typed.starts_with("about:");
        items.push_back(
            {is_url ? icons::globe() : icons::search_glass(), p.accent, typed,
             is_url
                 ? "Visit"
                 : ("Search with " +
                    std::string(search_engine_name(state.prefs.search_engine))),
             "Enter", navigate{typed}});
      }
    }
    if (state.prefs.suggest_open_tabs) {
      for (const tab &t : state.tabs) {
        if (items.size() >= fRows.size())
          break;
        if (t.id == state.active_tab && filter.empty())
          continue;
        if (!contains_ci(t.title, filter) && !contains_ci(t.url, filter))
          continue;
        items.push_back({icons::tabs_icon(), p.accent, t.title, t.url,
                         "Switch to Tab", select_tab{t.id}});
      }
    }
    if (state.prefs.suggest_bookmarks) {
      for (const auto &bm : state.bookmarks) {
        if (items.size() >= fRows.size())
          break;
        if (!contains_ci(bm.title, filter) && !contains_ci(bm.url, filter))
          continue;
        items.push_back({icons::star(true, m.nova_icons), p.accent, bm.title,
                         bm.url, "Bookmark", navigate{bm.url}});
      }
    }
    if (state.prefs.suggest_history) {
      for (const auto &h : state.history_log) {
        if (items.size() >= fRows.size())
          break;
        if (!contains_ci(h.title, filter) && !contains_ci(h.url, filter))
          continue;
        items.push_back({icons::history(), p.icon_dim, h.title, h.url,
                         "History", navigate{h.url}});
      }
    }

    if (items.empty()) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }

    const float row_h = 34.0f;
    const float content_h = static_cast<float>(items.size()) * row_h + 14.0f;
    const float mega_h = std::min(content_h, std::max(120.0f, max_h));
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = width,
         .height = mega_h,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.popup_radius,
         .background = p.popup_bg,
         .border = scene::Border{.colour = p.urlbar_focus_border, .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 6.0f},
         .visible = true});
    fScroll.update_extents(mega_h, content_h);
    const float sy = -fScroll.offset;
    const float row_w = width - (fScroll.max_offset > 0.5f ? 22.0f : 12.0f);
    for (std::size_t i = 0; i < fRows.size(); ++i) {
      if (i < items.size()) {
        fRows[i].configure(
            sink, p, m, std::move(items[i].icon), items[i].icon_col,
            std::move(items[i].primary), std::move(items[i].secondary),
            std::move(items[i].badge), i == 0, std::move(items[i].action),
            6.0f, 7.0f + static_cast<float>(i) * row_h + sy, row_w, row_h);
      } else {
        fRows[i].hide();
      }
    }
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    for (auto &row : fRows)
      f(row);
    f(fThumb);
  }
};

struct scrollable_context_menu : scene::Node {
  scroll_controller fScroll{};
  std::array<menu_row, 20> fRows{};
  nodes::Box<> fSep1{0u};
  nodes::Box<> fSep2{0u};
  nodes::Box<> fSep3{0u};
  nodes::Box<> fThumb{0u};

  scrollable_context_menu() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 36.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 36.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
      return;
    }
    if constexpr (std::same_as<Phase, scene::phase::target>)
      reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state, const tab *active,
                 const chrome_palette &p, const chrome_metrics &m,
                 bool can_back, bool can_forward, bool bookmarked, float win_w,
                 float win_h) {
    if (!state.context_menu.open()) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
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
          target ? target->id : (active ? active->id : tab_id{1});
      const bool is_pinned = target && target->pinned;
      entries.push_back({false, "New Tab", "Ctrl+T", new_tab{}, true});
      entries.push_back({false, "Reload Tab", "Ctrl+R", reload_tab{}, true});
      entries.push_back(
          {false, "Duplicate Tab", "", duplicate_tab{tid}, true});
      entries.push_back(
          {false, is_pinned ? "Unpin Tab" : "Pin Tab", "", pin_tab{tid}, true});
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
      entries.push_back({false, "Close Other Tabs", "", close_other_tabs{tid},
                         state.tabs.size() > 1});
    } else {
      entries.push_back({false, "Back", "Alt+Left", go_back{}, can_back});
      entries.push_back(
          {false, "Forward", "Alt+Right", go_forward{}, can_forward});
      entries.push_back({false, "Reload", "Ctrl+R", reload_tab{}, true});
      entries.push_back({true, "", "", std::nullopt, false});
      if (!state.context_menu.link_url.empty()) {
        entries.push_back({false, "Open Link in New Tab", "",
                           new_tab{state.context_menu.link_url}, true});
        entries.push_back({false, "Copy Link", "",
                           copy_text{state.context_menu.link_url}, true});
      }
      if (!state.context_menu.selection.empty())
        entries.push_back({false, "Copy", "Ctrl+C", page_copy{}, true});
      if (state.context_menu.is_editable)
        entries.push_back({false, "Paste", "Ctrl+V", page_paste{}, true});
      entries.push_back(
          {false, "Select All", "Ctrl+A", page_select_all{}, true});
      entries.push_back({true, "", "", std::nullopt, false});
      entries.push_back({false,
                         bookmarked ? "Remove Bookmark" : "Bookmark Page", "",
                         toggle_bookmark{}, true});
      entries.push_back(
          {false, "Find in Page", "Ctrl+F", toggle_find{}, true});

      // Append matching Firefox WebExtension context menu items (browser.menus).
      bool added_ext_sep = false;
      const bool has_link = !state.context_menu.link_url.empty();
      const bool has_sel = !state.context_menu.selection.empty();
      const bool is_edit = state.context_menu.is_editable;
      for (const auto &em : state.extension_menus) {
        const std::string_view ctx = em.contexts;
        const bool match =
            ctx.find("all") != std::string_view::npos ||
            ctx.find("page") != std::string_view::npos ||
            (has_link && ctx.find("link") != std::string_view::npos) ||
            (has_sel && ctx.find("selection") != std::string_view::npos) ||
            (is_edit && ctx.find("editable") != std::string_view::npos);
        if (!match)
          continue;
        if (!added_ext_sep) {
          entries.push_back({true, "", "", std::nullopt, false});
          added_ext_sep = true;
        }
        entries.push_back(
            {false, em.title, em.ext_name,
             click_extension_menu{em.ext_uuid, em.menu_id}, true});
      }
    }

    const float cw = 244.0f;
    const float row_h = 30.0f;
    float content_h = 12.0f;
    for (const auto &e : entries)
      content_h += e.sep ? 9.0f : row_h;
    const float ch = std::min(content_h, std::max(120.0f, win_h - 16.0f));
    const float cx =
        std::clamp(state.context_menu.x, 6.0f, std::max(6.0f, win_w - cw - 6.0f));
    const float cy =
        std::clamp(state.context_menu.y, 6.0f, std::max(6.0f, win_h - ch - 6.0f));

    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = cx,
         .y = cy,
         .width = cw,
         .height = ch,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.popup_radius,
         .background = p.popup_bg,
         .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
         .visible = true});
    fScroll.update_extents(ch, content_h);
    const float sy = -fScroll.offset;
    const float rw = cw - (fScroll.max_offset > 0.5f ? 21.0f : 10.0f);

    float ry = 6.0f;
    std::size_t row_idx = 0;
    int sep_idx = 0;
    fSep1.apply({.visible = false});
    fSep2.apply({.visible = false});
    fSep3.apply({.visible = false});
    for (const auto &e : entries) {
      if (e.sep) {
        nodes::Box<> *sep_box =
            sep_idx == 0 ? &fSep1
                         : (sep_idx == 1 ? &fSep2
                                         : (sep_idx == 2 ? &fSep3 : nullptr));
        ++sep_idx;
        if (sep_box) {
          sep_box->setColour(p.popup_separator);
          sep_box->apply({.anchor = scene::anchor::kTopLeft,
                          .x = 1.0f,
                          .y = ry + 4.0f + sy,
                          .width = cw - 2.0f,
                          .height = 1.0f,
                          .relativeSize = scene::axes::kNone,
                          .visible = true});
        }
        ry += 9.0f;
        continue;
      }
      if (row_idx < fRows.size()) {
        fRows[row_idx++].configure(sink, p, m, e.label, e.hint, e.action, 5.0f,
                                   ry + sy, rw, row_h, false, e.enabled);
      }
      ry += row_h;
    }
    for (std::size_t i = row_idx; i < fRows.size(); ++i)
      fRows[i].hide();
    fScroll.configure_thumb(fThumb, p.text_muted, cw, true);
  }

  void forEachChild(auto &&f) {
    f(fSep1);
    f(fSep2);
    f(fSep3);
    for (auto &r : fRows)
      f(r);
    f(fThumb);
  }
};

struct scrollable_ext_menu : scene::Node {
  scroll_controller fScroll{};
  nodes::Text fHeader{"Extensions", 14.0f, 0u, true};
  nodes::Box<> fSep1{0u};
  nodes::Text fEmptyText{"No Firefox extensions installed.", 12.5f, 0u, false};
  std::array<menu_row, 12> fExtRows{};
  nodes::Box<> fSep2{0u};
  menu_row fManageRow{};
  nodes::Box<> fThumb{0u};

  scrollable_ext_menu() { this->fState.fMasking = true; }
  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    } else if constexpr (std::same_as<Phase, scene::phase::target>) {
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m, float x,
                 float y, float max_h, bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
    const float w = 310.0f;
    const float row_h = 34.0f;
    std::vector<const extension_entry *> enabled_exts;
    for (const auto &e : state.extensions)
      if (e.enabled && enabled_exts.size() < fExtRows.size())
        enabled_exts.push_back(&e);

    const float list_h =
        enabled_exts.empty() ? 42.0f
                             : (static_cast<float>(enabled_exts.size()) * row_h);
    const float content_h = 44.0f + list_h + 46.0f;
    const float h = std::min(content_h, std::max(120.0f, max_h));
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = h,
                 .relativeSize = scene::axes::kNone,
                 .cornerRadius = m.popup_radius,
                 .background = p.popup_bg,
                 .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
                 .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
                 .visible = true});
    fScroll.update_extents(h, content_h);
    const float sy = -fScroll.offset;
    const float rw = w - 12.0f;

    fHeader.setColour(p.text);
    fHeader.apply({.anchor = scene::anchor::kTopLeft,
                   .x = 16.0f,
                   .y = 12.0f + sy,
                   .visible = true});
    fSep1.setColour(p.popup_separator);
    fSep1.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = 38.0f + sy,
                 .width = w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});

    float ry = 44.0f;
    if (enabled_exts.empty()) {
      fEmptyText.setColour(p.text_muted);
      fEmptyText.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 16.0f,
                        .y = ry + 10.0f + sy,
                        .visible = true});
      for (auto &r : fExtRows) r.hide();
      ry += 42.0f;
    } else {
      fEmptyText.apply({.visible = false});
      for (std::size_t i = 0; i < fExtRows.size(); ++i) {
        if (i < enabled_exts.size()) {
          const auto *e = enabled_exts[i];
          const std::string hint =
              !e->badge_text.empty()
                  ? e->badge_text
                  : (!e->popup_url.empty() ? "Popup" : "Run");
          fExtRows[i].configure(sink, p, m, e->name, hint,
                                activate_extension_action{e->uuid}, 6.0f,
                                ry + sy, rw, row_h);
          ry += row_h;
        } else {
          fExtRows[i].hide();
        }
      }
    }
    fSep2.setColour(p.popup_separator);
    fSep2.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = ry + 4.0f + sy,
                 .width = w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    fManageRow.configure(sink, p, m, "Manage Extensions", "about:addons",
                         open_addons{}, 6.0f, ry + 10.0f + sy, rw, 32.0f);
    fScroll.configure_thumb(fThumb, p.text_muted, w, true);
  }

  void forEachChild(auto &&f) {
    f(fHeader);
    f(fSep1);
    f(fEmptyText);
    for (auto &r : fExtRows) f(r);
    f(fSep2);
    f(fManageRow);
    f(fThumb);
  }
};

struct scrollable_app_menu : scene::Node {
  scroll_controller fScroll{};
  menu_row fNewTab{};
  menu_row fNewContainerTab{};
  menu_row fHome{};
  menu_row fBookmarks{};
  menu_row fHistory{};
  menu_row fDownloads{};
  menu_row fAddons{};
  menu_row fFind{};
  menu_row fReaderMode{};
  menu_row fViewSource{};
  menu_row fNewIdentity{};
  menu_row fPrivDashboard{};
  menu_row fVerticalTabs{};
  nodes::Box<> fSep1{0u};
  nodes::Text fZoomLabel{"Zoom", 13.0f, 0u, false};
  chrome_button fZoomOut{icons::minus()};
  text_pill_button fZoomReset{};
  chrome_button fZoomIn{icons::plus()};
  nodes::Box<> fSep2{0u};
  menu_row fSettings{};
  menu_row fSearchSettings{};
  menu_row fPrivacy{};
  menu_row fContainers{};
  menu_row fAboutConfig{};
  nodes::Box<> fSep3{0u};
  menu_row fTheme{};
  menu_row fEraProton{};
  menu_row fEraNova{};
  menu_row fEraPhoton{};
  menu_row fEraAustralis{};
  nodes::Box<> fSep4{0u};
  menu_row fQuit{};
  nodes::Box<> fThumb{0u};

  scrollable_app_menu() { this->fState.fMasking = true; }

  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 40.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
      return;
    }
    if constexpr (std::same_as<Phase, scene::phase::target>)
      reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m, int zoom,
                 float x, float y, float max_h, bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
    const float menu_w = 296.0f;
    const float row_h = 31.0f;
    const float content_h = row_h * 25.0f + 56.0f;
    const float menu_h = std::min(content_h, std::max(160.0f, max_h));
    this->apply(
        {.anchor = scene::anchor::kTopLeft,
         .x = x,
         .y = y,
         .width = menu_w,
         .height = menu_h,
         .relativeSize = scene::axes::kNone,
         .cornerRadius = m.popup_radius,
         .background = p.popup_bg,
         .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
         .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
         .visible = true});
    if (fScroll.update_extents(menu_h, content_h))
      this->markDamaged();
    const float sy = -fScroll.offset;
    const float rx = 6.0f;
    const float rw = menu_w - (fScroll.max_offset > 0.5f ? 22.0f : 12.0f);

    float ry = 8.0f;
    fNewTab.configure(sink, p, m, "New Tab", "Ctrl+T", new_tab{}, rx, ry + sy,
                      rw, row_h);
    ry += row_h;
    fNewContainerTab.configure(sink, p, m, "New Container Tab", "Work",
                               new_tab{"", tab_container::work}, rx, ry + sy,
                               rw, row_h);
    ry += row_h;
    fHome.configure(sink, p, m, "Home", "Alt+Home", go_home{}, rx, ry + sy, rw,
                    row_h);
    ry += row_h;
    fBookmarks.configure(
        sink, p, m,
        state.show_bookmarks_bar ? "Hide Bookmarks Toolbar"
                                 : "Show Bookmarks Toolbar",
        "Ctrl+Shift+B", toggle_bookmarks_bar{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fHistory.configure(sink, p, m, "History Sidebar", "",
                       set_sidebar_panel{sidebar_panel::history}, rx, ry + sy,
                       rw, row_h);
    ry += row_h;
    fDownloads.configure(sink, p, m, "Downloads", "Ctrl+J",
                         toggle_downloads_popup{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fAddons.configure(sink, p, m, "Add-ons and themes", "Ctrl+Shift+A",
                      open_addons{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fFind.configure(sink, p, m, "Find in Page", "Ctrl+F", toggle_find{}, rx,
                    ry + sy, rw, row_h);
    ry += row_h;
    fReaderMode.configure(sink, p, m, "Reader Mode", "Ctrl+Alt+R",
                          toggle_reader_mode{}, rx, ry + sy, rw, row_h,
                          state.prefs.reader_mode);
    ry += row_h;
    fViewSource.configure(sink, p, m, "View Page Source", "Ctrl+U",
                          view_page_source{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fNewIdentity.configure(sink, p, m, "New Identity (Burn Session)",
                           "Ctrl+Shift+U", new_identity{}, rx, ry + sy, rw,
                           row_h);
    ry += row_h;
    fPrivDashboard.configure(sink, p, m, "Privacy Dashboard", "Ctrl+Shift+P",
                             open_about_privacy{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fVerticalTabs.configure(sink, p, m, "Vertical Tabs",
                            state.vertical_tabs ? "On" : "Off",
                            toggle_vertical_tabs{}, rx, ry + sy, rw, row_h,
                            state.vertical_tabs);
    ry += row_h + 4.0f;

    fSep1.setColour(p.popup_separator);
    fSep1.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = ry + sy,
                 .width = menu_w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    ry += 5.0f;

    const float zoom_cy = ry + row_h * 0.5f + sy;
    fZoomLabel.setColour(p.text);
    fZoomLabel.apply({.anchor = scene::anchor::kTopLeft,
                      .origin = scene::anchor::kCentreLeft,
                      .x = rx + 12.0f,
                      .y = zoom_cy,
                      .visible = true});
    const float zb_h = 26.0f;
    const float zb_y = zoom_cy - zb_h * 0.5f;
    const float plus_x = rx + rw - 8.0f - 28.0f;
    const float pct_x = plus_x - 52.0f - 4.0f;
    const float minus_x = pct_x - 28.0f - 4.0f;
    fZoomOut.configure(sink, zoom_change{-10}, minus_x, zb_y, 28.0f, zb_h,
                       m.button_radius, 12.0f, p.toolbar_bg, p.popup_hover,
                       p.icon, true, true);
    fZoomReset.configure(sink, zoom_change{0}, std::to_string(zoom) + "%",
                         12.5f, pct_x, zb_y, 52.0f, zb_h, m.button_radius, 0u,
                         p.popup_hover, p.text, std::nullopt, true);
    fZoomIn.configure(sink, zoom_change{+10}, plus_x, zb_y, 28.0f, zb_h,
                      m.button_radius, 12.0f, p.toolbar_bg, p.popup_hover,
                      p.icon, true, true);
    ry += row_h + 4.0f;

    fSep2.setColour(p.popup_separator);
    fSep2.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = ry + sy,
                 .width = menu_w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    ry += 5.0f;

    fSettings.configure(sink, p, m, "Settings", "about:preferences",
                        open_settings{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fSearchSettings.configure(
        sink, p, m, "Search Settings",
        std::string(search_engine_name(state.prefs.search_engine)),
        set_prefs_section{"search"}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fPrivacy.configure(sink, p, m, "Privacy & Security",
                       std::string(tracking_level_name(
                           state.prefs.tracking_protection)),
                       set_prefs_section{"privacy"}, rx, ry + sy, rw, row_h,
                       state.prefs.tracking_protection > 0);
    ry += row_h;
    fContainers.configure(sink, p, m, "Containers", "4 isolated",
                          set_prefs_section{"containers"}, rx, ry + sy, rw,
                          row_h);
    ry += row_h;
    fAboutConfig.configure(sink, p, m, "Advanced Preferences", "about:config",
                           open_about_config{}, rx, ry + sy, rw, row_h);
    ry += row_h + 4.0f;

    fSep3.setColour(p.popup_separator);
    fSep3.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = ry + sy,
                 .width = menu_w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    ry += 5.0f;

    fTheme.configure(sink, p, m,
                     state.scheme == color_scheme::dark
                         ? "Theme: Dark  ->  Light"
                         : "Theme: Light  ->  Dark",
                     "", toggle_scheme{}, rx, ry + sy, rw, row_h);
    ry += row_h;
    fEraProton.configure(sink, p, m, "UI Era: Proton (136+)",
                         state.era == ui_era::proton ? "Active" : "",
                         set_era{ui_era::proton}, rx, ry + sy, rw, row_h,
                         state.era == ui_era::proton);
    ry += row_h;
    fEraNova.configure(sink, p, m, "UI Era: Nova (2026)",
                       state.era == ui_era::nova ? "Active" : "",
                       set_era{ui_era::nova}, rx, ry + sy, rw, row_h,
                       state.era == ui_era::nova);
    ry += row_h;
    fEraPhoton.configure(sink, p, m, "UI Era: Photon (57-88)",
                         state.era == ui_era::photon ? "Active" : "",
                         set_era{ui_era::photon}, rx, ry + sy, rw, row_h,
                         state.era == ui_era::photon);
    ry += row_h;
    fEraAustralis.configure(sink, p, m, "UI Era: Australis (29-56)",
                            state.era == ui_era::australis ? "Active" : "",
                            set_era{ui_era::australis}, rx, ry + sy, rw, row_h,
                            state.era == ui_era::australis);
    ry += row_h + 4.0f;

    fSep4.setColour(p.popup_separator);
    fSep4.apply({.anchor = scene::anchor::kTopLeft,
                 .x = 1.0f,
                 .y = ry + sy,
                 .width = menu_w - 2.0f,
                 .height = 1.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    ry += 5.0f;
    fQuit.configure(sink, p, m, "Quit", "Ctrl+Q", window_close{}, rx, ry + sy,
                    rw, row_h);

    fScroll.configure_thumb(fThumb, p.text_muted, menu_w, true);
  }

  void forEachChild(auto &&f) {
    f(fNewTab);
    f(fNewContainerTab);
    f(fHome);
    f(fBookmarks);
    f(fHistory);
    f(fDownloads);
    f(fAddons);
    f(fFind);
    f(fReaderMode);
    f(fViewSource);
    f(fNewIdentity);
    f(fPrivDashboard);
    f(fVerticalTabs);
    f(fSep1);
    f(fZoomLabel);
    f(fZoomOut);
    f(fZoomReset);
    f(fZoomIn);
    f(fSep2);
    f(fSettings);
    f(fSearchSettings);
    f(fPrivacy);
    f(fContainers);
    f(fAboutConfig);
    f(fSep3);
    f(fTheme);
    f(fEraProton);
    f(fEraNova);
    f(fEraPhoton);
    f(fEraAustralis);
    f(fSep4);
    f(fQuit);
    f(fThumb);
  }
};

// Mobile / Fenix-style touch Tab Tray row + scrollable Tab Tray sheet.
struct mobile_tab_tray_row : scene::Node {
  nodes::Box<> fAccentBar{0u};
  nodes::Text fTitle{"", 13.5f, 0u, true};
  nodes::Text fUrl{"", 11.5f, 0u, false};
  chrome_button fCloseBtn{icons::close_small()};
  requests *fSink = nullptr;
  tab_id fTabId{};

  mobile_tab_tray_row() {
    fTitle.setElided(true);
    fUrl.setElided(true);
  }

  [[nodiscard]] bool acceptsInput() const { return fSink != nullptr; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (fSink)
      fSink->ask(select_tab{fTabId});
    return true;
  }

  void hide() {
    fSink = nullptr;
    this->apply({.visible = false});
    fAccentBar.apply({.visible = false});
    fTitle.apply({.visible = false});
    fUrl.apply({.visible = false});
    fCloseBtn.apply({.visible = false});
  }

  void configure(requests *sink, const chrome_palette &p,
                 const chrome_metrics &m, const tab &one, bool active,
                 bool can_close, float x, float y, float width, float height) {
    fSink = sink;
    fTabId = one.id;
    const colour bg =
        active ? p.button_checked_bg
               : (this->fState.hovered() ? p.popup_hover : p.urlbar_bg);
    const colour border_col = active ? p.accent : p.popup_border;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = width,
                 .height = height,
                 .relativeSize = scene::axes::kNone,
                 .background = bg,
                 .cornerRadius = m.button_radius + 4.0f,
                 .border = scene::Border{.colour = border_col,
                                         .width = active ? 1.5f : 1.0f},
                 .visible = true});
    const bool has_c = one.container != tab_container::none;
    fAccentBar.setColour(has_c ? container_colour(one.container) : p.accent);
    fAccentBar.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 6.0f,
                      .y = 8.0f,
                      .width = 3.0f,
                      .height = std::max(8.0f, height - 16.0f),
                      .relativeSize = scene::axes::kNone,
                      .cornerRadius = 1.5f,
                      .visible = has_c || active});
    const float text_x = (has_c || active) ? 16.0f : 12.0f;
    const float close_w = can_close ? 36.0f : 0.0f;
    const float text_w = std::max(60.0f, width - text_x - close_w - 10.0f);
    fTitle.setText(one.title.empty() ? "New Tab" : one.title);
    fTitle.setColour(p.text);
    fTitle.apply({.anchor = scene::anchor::kTopLeft,
                  .x = text_x,
                  .y = 9.0f,
                  .maxWidth = text_w,
                  .visible = true});
    const url_parts parts = split_url_domain(one.url);
    fUrl.setText(parts.host.empty() ? one.url : std::string(parts.host));
    fUrl.setColour(p.text_muted);
    fUrl.apply({.anchor = scene::anchor::kTopLeft,
                .x = text_x,
                .y = 30.0f,
                .maxWidth = text_w,
                .visible = true});
    fCloseBtn.configure(sink, close_tab{one.id}, width - 40.0f,
                        (height - 32.0f) * 0.5f, 32.0f, 32.0f, m.button_radius,
                        12.0f, 0u, p.close_hover_bg, p.icon_dim, can_close,
                        can_close);
  }

  void forEachChild(auto &&f) {
    f(fAccentBar);
    f(fTitle);
    f(fUrl);
    f(fCloseBtn);
  }
};

struct scrollable_tab_tray : scene::Node {
  scroll_controller fScroll{};
  nodes::Box<> fHeaderBg{0u};
  nodes::Text fHeading{"Tabs", 15.0f, 0u, true};
  text_pill_button fNewTabBtn{};
  chrome_button fCloseBtn{icons::close_small()};
  nodes::Box<> fHeaderSep{0u};
  std::array<mobile_tab_tray_row, 32> fRows{};
  nodes::Box<> fThumb{0u};

  scrollable_tab_tray() { this->fState.fMasking = true; }
  [[nodiscard]] bool acceptsInput() const { return true; }

  using Node::onPointer;
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 48.0f))
      this->markDamaged();
    reply.handle();
  }
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fScroll.wheel(at.dy, 48.0f))
      this->markDamaged();
    reply.handle();
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::down &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.begin_bar_drag(fState.fBounds, at.x, at.y)) {
      reply.capturePointer();
      this->markDamaged();
      reply.handle();
    } else if constexpr (std::same_as<Phase, scene::phase::target>) {
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::move &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    bool became = false;
    if (fScroll.update_bar_drag(at.y, &became)) {
      if (became)
        reply.capturePointer();
      this->markDamaged();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::up &at,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (at.button == 1 && fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }
  template <class Phase>
  void onPointer(const Phase &, const scene::pointer::cancel &,
                 scene::PointerReply &reply)
    requires(std::same_as<Phase, scene::phase::capture> ||
             std::same_as<Phase, scene::phase::target>)
  {
    if (fScroll.finish_drag()) {
      reply.releasePointer();
      reply.handle();
    }
  }

  void configure(requests *sink, const browser_state &state,
                 const chrome_palette &p, const chrome_metrics &m, float x,
                 float y, float width, float max_h, bool visible) {
    if (!visible) {
      fScroll.reset();
      this->apply({.visible = false});
      return;
    }
    const float header_h = 48.0f;
    const float row_h = 54.0f;
    const float row_gap = 8.0f;
    const std::size_t shown = std::min(state.tabs.size(), fRows.size());
    const float list_h =
        10.0f + static_cast<float>(shown) * (row_h + row_gap) + 6.0f;
    const float tray_h = std::min(max_h, header_h + list_h);
    const float tray_y = std::max(y, y + max_h - tray_h);

    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = tray_y,
                 .width = width,
                 .height = tray_h,
                 .relativeSize = scene::axes::kNone,
                 .background = p.popup_bg,
                 .cornerRadius = m.popup_radius,
                 .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
                 .shadow = scene::Shadow{.colour = 0x70000000u, .offsetY = 6.0f},
                 .visible = true});

    fScroll.update_extents(std::max(40.0f, tray_h - header_h), list_h);
    const float sy = -fScroll.offset;

    fHeaderBg.setColour(p.popup_bg);
    fHeaderBg.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 1.0f,
                     .y = 1.0f,
                     .width = std::max(0.0f, width - 2.0f),
                     .height = std::max(0.0f, header_h - 1.0f),
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = m.popup_radius,
                     .visible = true});

    fHeading.setText("Tabs (" + std::to_string(state.tabs.size()) + ")");
    fHeading.setColour(p.text);
    fHeading.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 14.0f,
                    .y = 14.0f,
                    .visible = true});
    fNewTabBtn.configure(sink, new_tab{}, "+ New Tab", 12.5f, width - 134.0f,
                         9.0f, 88.0f, 30.0f, m.button_radius, p.accent,
                         p.button_hover_bg, 0xFFFFFFFFu, std::nullopt, true);
    fCloseBtn.configure(sink, close_popups{}, width - 40.0f, 8.0f, 32.0f, 32.0f,
                        m.button_radius, 12.0f, 0u, p.button_hover_bg,
                        p.icon_dim, true, true);
    fHeaderSep.setColour(p.popup_border);
    fHeaderSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 1.0f,
                      .y = header_h - 1.0f,
                      .width = width - 2.0f,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});

    const bool can_close = state.tabs.size() > 1;
    for (std::size_t i = 0; i < fRows.size(); ++i) {
      if (i < shown) {
        const float ry = header_h + 10.0f +
                         static_cast<float>(i) * (row_h + row_gap) + sy;
        if (ry + row_h < header_h || ry > tray_h) {
          fRows[i].hide();
          continue;
        }
        const tab &one = state.tabs[i];
        fRows[i].configure(sink, p, m, one, one.id == state.active_tab,
                           can_close, 10.0f, ry, width - 20.0f, row_h);
      } else {
        fRows[i].hide();
      }
    }
    fScroll.configure_thumb(fThumb, p.text_muted, width, true);
  }

  void forEachChild(auto &&f) {
    for (auto &row : fRows)
      f(row);
    f(fHeaderBg);
    f(fHeaderSep);
    f(fHeading);
    f(fNewTabBtn);
    f(fCloseBtn);
    f(fThumb);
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
  chrome_button fHomeBtn{icons::home()};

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

  // Separate Search Bar (Australis default or enabled in about:preferences#search).
  nodes::Box<> fSearchBox{0u};
  nodes::Icon fSearchGlassIcon{icons::search_glass(), 0u};
  std::shared_ptr<text_sink> fSearchSink = std::make_shared<text_sink>();
  widgets::TextArea<search_submit_cb> fSearchInput{
      widgets::Theme{}, "Search", search_submit_cb{fSearchSink}};

  // Right / Left NavBar utility controls.
  std::array<ext_toolbar_button, 6> fExtBtns{};
  chrome_button fExtPuzzleBtn{icons::extension()};
  chrome_button fDownloadsBtn{icons::downloads()};
  chrome_button fSidebarBtn{icons::sidebar(false)};
  chrome_button fMenuBtn{icons::app_menu()};

  // Android portrait bottom-bar controls (Firefox Fenix layout).
  nodes::Box<> fMobileBarSep{0u};
  chrome_button fMobileNewTabBtn{icons::plus()};
  text_pill_button fMobileTabsBtn{};

  // Bookmarks bar items.
  std::vector<std::unique_ptr<bookmark_node>> fBookmarkNodes;

  // Firefox 136+ Revamped Sidebar (Scrollable Vertical Tabs + Fixed Tools rail).
  nodes::Box<> fVertBg{0u};
  nodes::Box<> fVertSep{0u};
  scrollable_vert_tabs fVertTabsScroller{};
  nodes::Box<> fVertToolsSep{0u};
  chrome_button fSideBookmarksBtn{icons::bookmarks_icon()};
  chrome_button fSideHistoryBtn{icons::history()};
  chrome_button fSideTabsToggleBtn{icons::tabs_icon()};
  chrome_button fSideSettingsBtn{icons::settings()};

  // Secondary Sidebar Panel (Bookmarks / History) with scrollable list.
  nodes::Box<> fPanelBg{0u};
  nodes::Box<> fPanelSep{0u};
  nodes::Text fPanelHeading{"", 14.0f, 0u, true};
  chrome_button fPanelCloseBtn{icons::close_small()};
  nodes::Box<> fPanelHeaderSep{0u};
  scrollable_sidebar_panel fSidebarPanel{};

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

  // Scrollable popup panels (clip + mouse wheel + scrollbar thumb).
  scrollable_identity_popup fIdentityPopup{};
  scrollable_downloads_popup fDownloadsPopup{};
  scrollable_ext_menu fExtMenuPopup{};
  ext_popup_panel fExtPopupPanel{};
  scrollable_megabar_popup fMegabarPopup{};
  scrollable_context_menu fCtxPopup{};
  scrollable_app_menu fMenuPopup{};
  scrollable_tab_tray fTabTrayPopup{};

  // Photon Page Actions popup & Firefox Confirm Close Multiple Tabs modal.
  nodes::Box<> fPageActionsCard{0u};
  menu_row fPaCleanCopy{};
  menu_row fPaReader{};
  menu_row fPaSource{};
  menu_row fPaCert{};
  menu_row fPaBookmark{};
  menu_row fPaPrivDash{};

  nodes::Box<> fConfirmCloseCard{0u};
  nodes::Text fConfirmCloseTitle{"Close multiple tabs?", 15.0f, 0u, true};
  nodes::Text fConfirmCloseBody{"", 12.5f, 0u, false};
  text_pill_button fConfirmCloseCancel{};
  text_pill_button fConfirmCloseOk{};

  requests *fSink = nullptr;
  tab_id fSyncedTab{};
  std::string fSyncedUrl;
  std::vector<tab_id> fKnownTabIds;
  std::size_t fActiveTabSlot = 0;
  float fLastTabStripH = 0.0f;
  bool fLastVerticalTabs = false;
  bool fIsAndroid = false;
  std::optional<bool> fAppliedNovaIcons;
  std::optional<bool> fAppliedLoadingIcon;
  std::unordered_map<std::uint64_t, cached_favicon> fFavicons;
  std::unordered_map<std::string, cached_favicon> fExtIcons;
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
  }

  [[nodiscard]] widgets::TextArea<url_submit> &url_input() noexcept {
    return fUrlInput;
  }

  [[nodiscard]] const skia::SkRect &viewport_bounds() const noexcept {
    return fViewport.fState.fBounds;
  }

  using Node::onPointer;
  void onPointer(scene::phase::bubble, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fSink && !fLastVerticalTabs && fLastTabStripH > 1.0f &&
        at.y <= fLastTabStripH) {
      fSink->ask(scroll_tabs{at.dy > 0.0f ? -1 : +1});
      reply.handle();
    }
  }
  void onPointer(scene::phase::target, const scene::pointer::scroll &at,
                 scene::PointerReply &reply) {
    if (fSink && !fLastVerticalTabs && fLastTabStripH > 1.0f &&
        at.y <= fLastTabStripH) {
      fSink->ask(scroll_tabs{at.dy > 0.0f ? -1 : +1});
      reply.handle();
    }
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
      if (fIsAndroid) {
        fSink->ask(android_back{});
      } else {
        fSink->ask(close_popups{});
        fSink->ask(close_find{});
      }
      reply.handle();
    } else if (alt && !ctrl && press.key == keys::kLeft) {
      fSink->ask(go_back{});
      reply.handle();
    } else if (alt && !ctrl && press.key == keys::kRight) {
      fSink->ask(go_forward{});
      reply.handle();
    } else if (alt && !ctrl && press.key == keys::kHome) {
      fSink->ask(go_home{});
      reply.handle();
    } else if (ctrl && !shift && press.key == keys::kQ) {
      fSink->ask(window_close{});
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
    } else if (ctrl && alt && press.key == keys::kR) {
      fSink->ask(toggle_reader_mode{});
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
    } else if (ctrl && !shift && press.key == keys::kD) {
      fSink->ask(toggle_bookmark{});
      reply.handle();
    } else if (ctrl && !shift && press.key == keys::kH) {
      fSink->ask(set_sidebar_panel{sidebar_panel::history});
      reply.handle();
    } else if (ctrl && !shift && press.key == keys::kB) {
      fSink->ask(set_sidebar_panel{sidebar_panel::bookmarks});
      reply.handle();
    } else if (ctrl && !shift && press.key == keys::kU) {
      fSink->ask(view_page_source{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kU) {
      fSink->ask(new_identity{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kDelete) {
      fSink->ask(open_prefs_dialog{prefs_dialog::clear_data});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kP) {
      fSink->ask(open_about_privacy{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kI) {
      fSink->ask(open_about_certificate{});
      reply.handle();
    } else if (ctrl && press.key == keys::k0) {
      fSink->ask(zoom_change{0});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kB) {
      fSink->ask(toggle_bookmarks_bar{});
      reply.handle();
    } else if (ctrl && shift && press.key == keys::kA) {
      fSink->ask(open_addons{});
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

  skia::Sp<skia::SkImage> ext_icon_for(const std::string &uuid) const {
    const auto it = fExtIcons.find(uuid);
    return it == fExtIcons.end() ? nullptr : it->second.image;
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
    if (eng) {
      for (const extension_entry &ext : state.extensions) {
        if (ext.icon_rev > 0 && ext.icon_w > 0 && ext.icon_h > 0) {
          cached_favicon &slot = fExtIcons[ext.uuid];
          int iw = 0, ih = 0;
          if (eng->copy_extension_icon_if_newer(ext.uuid, ext.icon_rev,
                                                ext.icon_w, ext.icon_h,
                                                slot.rev, fFaviconScratch, iw,
                                                ih)) {
            slot.image = skia::imageFromRGBA(iw, ih, fFaviconScratch.data());
            any_visual_update = true;
          }
        }
      }
    }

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

    // 1. Horizontal TabsToolbar (collapsed in Vertical Tabs or Android portrait bottom-bar mode).
    fIsAndroid = state.is_android;
    const bool mobile_bottom_ui =
        state.is_android && state.prefs.android_bottom_toolbar && width < 680.0f;
    const float safe_top = state.is_android ? state.safe_inset_top : 0.0f;
    const float safe_bottom = state.is_android ? state.safe_inset_bottom : 0.0f;
    const bool show_horiz_tabs = !state.vertical_tabs && !mobile_bottom_ui;
    const float tab_strip_h = show_horiz_tabs ? m.tab_strip_height : 0.0f;
    fLastTabStripH = tab_strip_h;
    fLastVerticalTabs = state.vertical_tabs || mobile_bottom_ui;

    fFrameBg.setColour(p.frame_bg);
    fFrameBg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = 0.0f,
                    .width = width,
                    .height = safe_top + tab_strip_h,
                    .relativeSize = scene::axes::kNone,
                    .visible = show_horiz_tabs || safe_top > 0.0f});

    const bool has_strip_sep =
        show_horiz_tabs && (p.tab_strip_bottom_border >> 24) != 0;
    fTabStripSep.setColour(p.tab_strip_bottom_border);
    fTabStripSep.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 0.0f,
                        .y = safe_top + tab_strip_h - 1.0f,
                        .width = width,
                        .height = 1.0f,
                        .relativeSize = scene::axes::kNone,
                        .visible = has_strip_sep});

    const bool show_win_controls = !state.is_android;
    const float win_btn_w = 38.0f;
    const float win_controls_w =
        show_win_controls ? (win_btn_w * 3.0f + 8.0f) : 0.0f;
    const float win_x0 = std::max(0.0f, width - win_btn_w * 3.0f - 4.0f);

    if (show_horiz_tabs) {
      const float win_btn_h =
          m.floating_tabs ? 30.0f : (m.tab_strip_height - 2.0f);
      const float win_btn_y = safe_top + (m.tab_strip_height - win_btn_h) * 0.5f;
      const float win_radius = m.floating_tabs ? m.button_radius : 0.0f;
      fWinMinBtn.configure(sink, window_minimize{}, win_x0, win_btn_y,
                           win_btn_w, win_btn_h, win_radius, 12.0f, 0u,
                           p.button_hover_bg, p.icon_dim, show_win_controls,
                           show_win_controls);
      fWinMaxBtn.configure(sink, window_maximize{}, win_x0 + win_btn_w,
                           win_btn_y, win_btn_w, win_btn_h, win_radius, 12.0f,
                           0u, p.button_hover_bg, p.icon_dim, show_win_controls,
                           show_win_controls);
      fWinCloseBtn.configure(sink, window_close{}, win_x0 + win_btn_w * 2.0f,
                             win_btn_y, win_btn_w, win_btn_h, win_radius, 12.0f,
                             0u, p.close_hover_bg, p.icon_dim,
                             show_win_controls, show_win_controls);
    }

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
      for (std::size_t i = 0; i < tab_count; ++i) {
        const tab &one = state.tabs[i];
        if (!one.pinned)
          continue;
        const bool selected = (one.id == state.active_tab);
        if (selected)
          fActiveTabSlot = i;
        fTabs[i]->configure(sink, p, m, one, favicon_for(one.id), selected,
                            false, tab_x, safe_top + m.tab_margin_y, pinned_w,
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
            safe_top + (m.tab_strip_height - 26.0f) * 0.5f, scroll_btn_w, 26.0f,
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
                            draw_sep, tab_x, safe_top + m.tab_margin_y, tab_w,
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
            safe_top + (m.tab_strip_height - 26.0f) * 0.5f, scroll_btn_w, 26.0f,
            m.button_radius, 12.0f, 0u, p.button_hover_bg,
            scroll_off < max_scroll ? p.icon : p.icon_disabled,
            scroll_off < max_scroll, true);
        tab_x += scroll_btn_w + 4.0f;
      } else {
        fTabScrollRightBtn.apply({.visible = false});
      }

      fNewTabBtn.configure(sink, new_tab{},
                           tab_x + (m.curved_tabs ? 12.0f : 4.0f),
                           safe_top + (m.tab_strip_height - new_tab_btn_size) * 0.5f,
                           new_tab_btn_size, new_tab_btn_size, m.button_radius,
                           13.5f, 0u, p.button_hover_bg, p.icon_dim, true, true);
    } else {
      for (auto &t : fTabs)
        t->hide();
      fTabScrollLeftBtn.apply({.visible = false});
      fTabScrollRightBtn.apply({.visible = false});
      fNewTabBtn.apply({.visible = false});
    }

    // 2. NavBar (Desktop top bar OR Android portrait Fenix bottom 2-row bar).
    const float mobile_url_h = 46.0f;
    const float mobile_act_h = 46.0f;
    const float mobile_bar_h = mobile_url_h + mobile_act_h;
    const float mobile_bar_y =
        std::max(safe_top + 120.0f, height - safe_bottom - mobile_bar_h);
    const float nav_y = mobile_bottom_ui ? mobile_bar_y : (safe_top + tab_strip_h);
    const float nav_h = mobile_bottom_ui ? (mobile_bar_h + safe_bottom) : m.navbar_height;
    fNavBg.setColour(p.toolbar_bg);
    fNavBg.apply({.anchor = scene::anchor::kTopLeft,
                  .x = 0.0f,
                  .y = nav_y,
                  .width = width,
                  .height = nav_h,
                  .relativeSize = scene::axes::kNone,
                  .visible = true});
    fMobileBarSep.setColour(p.chrome_separator);
    fMobileBarSep.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 0.0f,
                         .y = mobile_bar_y + mobile_url_h,
                         .width = width,
                         .height = 1.0f,
                         .relativeSize = scene::axes::kNone,
                         .visible = mobile_bottom_ui});

    const float btn_y = nav_y + (m.navbar_height - m.button_size) * 0.5f;
    const float btn_gap = 2.0f;
    float left_x = 8.0f;

    if (state.vertical_tabs && !mobile_bottom_ui) {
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
    const bool narrow_nav = width < 560.0f;
    const bool show_fwd = !narrow_nav || can_forward;
    const bool show_home = !narrow_nav;
    const request reload_action =
        loading_now ? request{stop_load{}} : request{reload_tab{}};
    float right_x = width - 8.0f;
    float downloads_btn_x = right_x;
    float ext_puzzle_x = right_x;
    float urlbar_y = nav_y + (m.navbar_height - m.urlbar_height) * 0.5f;
    float urlbar_cy = urlbar_y + m.urlbar_height * 0.5f;
    float urlbar_right_edge = right_x - 10.0f;

    if (mobile_bottom_ui) {
      // Fenix portrait layout: Row 1 = full-width Urlbar + Reload;
      // Row 2 = 5 thumb-friendly 44x40 controls [Back, Forward, +, Tabs, Menu].
      const float rbtn_w = 40.0f;
      const float rbtn_h = 36.0f;
      urlbar_y = mobile_bar_y + (mobile_url_h - m.urlbar_height) * 0.5f;
      urlbar_cy = urlbar_y + m.urlbar_height * 0.5f;
      fReloadBtn.configure(sink, reload_action, width - 8.0f - rbtn_w,
                           mobile_bar_y + (mobile_url_h - rbtn_h) * 0.5f,
                           rbtn_w, rbtn_h, m.button_radius,
                           loading_now ? 12.0f : 16.0f, 0u, p.button_hover_bg,
                           p.icon, true, true);
      urlbar_right_edge = width - 8.0f - rbtn_w - 6.0f;
      left_x = 8.0f;

      const float col_w = width / 5.0f;
      const float act_w = 44.0f;
      const float act_h = 40.0f;
      const float act_y = mobile_bar_y + mobile_url_h + (mobile_act_h - act_h) * 0.5f;
      const auto col_x = [&](int idx) {
        return col_w * static_cast<float>(idx) + (col_w - act_w) * 0.5f;
      };
      fBackBtn.configure(sink, go_back{}, col_x(0), act_y, act_w, act_h,
                         m.button_radius, 17.0f, 0u, p.button_hover_bg,
                         can_back ? p.icon : p.icon_disabled, can_back, true);
      fForwardBtn.configure(sink, go_forward{}, col_x(1), act_y, act_w, act_h,
                            m.button_radius, 17.0f, 0u, p.button_hover_bg,
                            can_forward ? p.icon : p.icon_disabled,
                            can_forward, true);
      fMobileNewTabBtn.configure(sink, new_tab{}, col_x(2), act_y, act_w, act_h,
                                 m.button_radius, 16.5f, 0u, p.button_hover_bg,
                                 p.icon, true, true);
      const std::string tab_badge =
          tab_count > 99 ? "99+" : std::to_string(tab_count);
      fMobileTabsBtn.configure(
          sink, toggle_tab_tray{}, tab_badge, 12.5f,
          col_w * 3.0f + (col_w - 30.0f) * 0.5f,
          mobile_bar_y + mobile_url_h + (mobile_act_h - 28.0f) * 0.5f,
          30.0f, 28.0f, 6.0f,
          state.tab_tray_open ? p.button_checked_bg : 0u, p.button_hover_bg,
          state.tab_tray_open ? p.accent : p.icon,
          scene::Border{.colour = state.tab_tray_open ? p.accent : p.icon,
                        .width = 1.6f},
          true);
      fMenuBtn.configure(sink, toggle_app_menu{}, col_x(4), act_y, act_w, act_h,
                         m.button_radius, 17.0f,
                         state.app_menu_open ? p.button_hover_bg : 0u,
                         p.button_hover_bg, p.icon, true, true);

      // Hide desktop-only controls in portrait mobile bottom-bar mode.
      fWinMinBtn.apply({.visible = false});
      fWinMaxBtn.apply({.visible = false});
      fWinCloseBtn.apply({.visible = false});
      fHomeBtn.apply({.visible = false});
      fSidebarBtn.apply({.visible = false});
      fDownloadsBtn.apply({.visible = false});
      fExtPuzzleBtn.apply({.visible = false});
      for (auto &eb : fExtBtns)
        eb.hide();
      fSearchBox.apply({.visible = false});
      fSearchGlassIcon.apply({.visible = false});
      fSearchInput.apply({.visible = false});
    } else {
      fMobileNewTabBtn.apply({.visible = false});
      fMobileTabsBtn.apply({.visible = false});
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
                              can_forward && show_fwd, show_fwd);
        if (show_fwd)
          left_x += m.button_size + 6.0f;
        fReloadBtn.configure(sink, reload_action, left_x, btn_y, m.button_size,
                             m.button_size, m.button_radius,
                             loading_now ? 11.0f : 14.0f, 0u, p.button_hover_bg,
                             p.icon, true, true);
        left_x += m.button_size + 4.0f;
        fHomeBtn.configure(sink, go_home{}, left_x, btn_y, m.button_size,
                           m.button_size, m.button_radius, 14.0f, 0u,
                           p.button_hover_bg, p.icon, show_home, show_home);
        if (show_home)
          left_x += m.button_size + 8.0f;
        else
          left_x += 4.0f;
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
                              can_forward && show_fwd, show_fwd);
        if (show_fwd)
          left_x += m.button_size + btn_gap;
        fReloadBtn.configure(sink, reload_action, left_x, btn_y, m.button_size,
                             m.button_size, m.button_radius,
                             loading_now ? 11.5f : 15.0f, 0u, p.button_hover_bg,
                             p.icon, true, true);
        left_x += m.button_size + btn_gap;
        fHomeBtn.configure(sink, go_home{}, left_x, btn_y, m.button_size,
                           m.button_size, m.button_radius, 14.5f, 0u,
                           p.button_hover_bg, p.icon, show_home, show_home);
        if (show_home)
          left_x += m.button_size + 10.0f;
        else
          left_x += 6.0f;
      }

      if (state.vertical_tabs) {
        const float nav_win_h = 30.0f;
        const float nav_win_y = nav_y + (m.navbar_height - nav_win_h) * 0.5f;
        fWinMinBtn.configure(sink, window_minimize{}, win_x0, nav_win_y,
                             win_btn_w, nav_win_h, m.button_radius, 12.0f, 0u,
                             p.button_hover_bg, p.icon_dim, show_win_controls,
                             show_win_controls);
        fWinMaxBtn.configure(sink, window_maximize{}, win_x0 + win_btn_w,
                             nav_win_y, win_btn_w, nav_win_h, m.button_radius,
                             12.0f, 0u, p.button_hover_bg, p.icon_dim,
                             show_win_controls, show_win_controls);
        fWinCloseBtn.configure(sink, window_close{}, win_x0 + win_btn_w * 2.0f,
                               nav_win_y, win_btn_w, nav_win_h, m.button_radius,
                               12.0f, 0u, p.close_hover_bg, p.icon_dim,
                               show_win_controls, show_win_controls);
        if (show_win_controls)
          right_x = win_x0 - 8.0f;
      }

      right_x -= m.button_size;
      fMenuBtn.configure(sink, toggle_app_menu{}, right_x, btn_y, m.button_size,
                         m.button_size, m.button_radius, 15.0f,
                         state.app_menu_open ? p.button_hover_bg : 0u,
                         p.button_hover_bg, p.icon, true, true);
      if (!state.vertical_tabs) {
        const bool show_sidebar_btn = !narrow_nav;
        if (show_sidebar_btn)
          right_x -= m.button_size + btn_gap;
        fSidebarBtn.set_shape(icons::sidebar(state.sidebar_open));
        fSidebarBtn.configure(sink, toggle_sidebar{}, right_x, btn_y,
                              m.button_size, m.button_size, m.button_radius,
                              15.0f, state.sidebar_open ? p.button_hover_bg : 0u,
                              p.button_hover_bg, p.icon, show_sidebar_btn,
                              show_sidebar_btn);
      }
      const bool show_dl_btn = !narrow_nav;
      if (show_dl_btn)
        right_x -= m.button_size + btn_gap;
      downloads_btn_x = right_x;
      bool any_dl_active = false;
      for (const auto &d : state.downloads)
        if (d.in_progress)
          any_dl_active = true;
      fDownloadsBtn.configure(
          sink, toggle_downloads_popup{}, right_x, btn_y, m.button_size,
          m.button_size, m.button_radius, 15.0f,
          state.downloads_popup_open ? p.button_hover_bg : 0u, p.button_hover_bg,
          (state.downloads_popup_open || any_dl_active) ? p.accent : p.icon_dim,
          show_dl_btn, show_dl_btn);

      const bool show_ext_btn = state.engine_has_extensions;
      if (show_ext_btn)
        right_x -= m.button_size + btn_gap;
      ext_puzzle_x = right_x;
      const bool ext_active =
          state.ext_menu_open || !state.active_ext_popup_uuid.empty();
      fExtPuzzleBtn.configure(
          sink, toggle_ext_menu{}, right_x, btn_y, m.button_size, m.button_size,
          m.button_radius, 15.0f, ext_active ? p.button_hover_bg : 0u,
          p.button_hover_bg,
          (ext_active || !state.extensions.empty()) ? p.accent : p.icon_dim,
          show_ext_btn, show_ext_btn);

      // Pinned enabled Firefox extension toolbar action buttons (up to 6).
      std::vector<const extension_entry *> visible_exts;
      for (const auto &e : state.extensions)
        if (e.enabled && visible_exts.size() < fExtBtns.size())
          visible_exts.push_back(&e);
      for (std::size_t i = 0; i < fExtBtns.size(); ++i) {
        if (i < visible_exts.size() && width >= 620.0f) {
          const auto *e = visible_exts[visible_exts.size() - 1 - i];
          right_x -= m.button_size + btn_gap;
          fExtBtns[i].configure(sink, p, m, *e, ext_icon_for(e->uuid),
                                state.active_ext_popup_uuid == e->uuid, right_x,
                                btn_y, m.button_size);
        } else {
          fExtBtns[i].hide();
        }
      }

      // Separate Search Bar (Australis default or enabled in about:preferences#search).
      const bool show_search_bar =
          (m.separate_search_bar || state.prefs.separate_search_bar) &&
          width >= 680.0f;
      urlbar_right_edge = right_x - 10.0f;
      if (show_search_bar) {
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
    }

    // Unified Firefox Urlbar.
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
    const bool shield_accent =
        state.identity_popup_open ||
        (active && (active->blocked_trackers > 0 || active->blocked_images > 0));
    fShieldBtn.configure(
        sink, toggle_identity_popup{}, urlbar_x + 3.0f, id_btn_y, 24.0f,
        id_btn_h, m.button_radius, 14.5f,
        state.identity_popup_open ? p.button_hover_bg : 0u, p.button_hover_bg,
        shield_accent ? p.accent : p.icon_dim, true, !m.separate_search_bar);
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
      fPageActionsBtn.configure(sink, toggle_page_actions{}, action_x,
                                urlbar_y + 3.0f, action_size, action_size,
                                m.button_radius, 14.0f, 0u, p.button_hover_bg,
                                state.page_actions_open ? p.accent : p.icon_dim,
                                true, true);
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

    // 3. PersonalToolbar (Bookmarks bar; hidden in mobile portrait bottom-bar mode).
    const bool show_bm_bar = state.show_bookmarks_bar && !mobile_bottom_ui;
    float chrome_bottom = mobile_bottom_ui ? (mobile_bar_y - 1.0f)
                                           : (nav_y + m.navbar_height);
    fBookmarksBg.setColour(p.toolbar_bg);
    fBookmarksBg.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 0.0f,
                        .y = chrome_bottom,
                        .width = width,
                        .height = m.bookmarks_height,
                        .relativeSize = scene::axes::kNone,
                        .visible = show_bm_bar});

    while (fBookmarkNodes.size() < state.bookmarks.size())
      fBookmarkNodes.push_back(std::make_unique<bookmark_node>());
    if (show_bm_bar) {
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

    fChromeSep.setColour(p.chrome_separator);
    fChromeSep.apply({.anchor = scene::anchor::kTopLeft,
                      .x = 0.0f,
                      .y = chrome_bottom,
                      .width = width,
                      .height = 1.0f,
                      .relativeSize = scene::axes::kNone,
                      .visible = true});
    const float content_y = mobile_bottom_ui ? safe_top : (chrome_bottom + 1.0f);
    const float content_bottom =
        mobile_bottom_ui ? (mobile_bar_y - 1.0f) : (height - safe_bottom);
    const float find_h = state.find.open ? (m.findbar_height + 1.0f) : 0.0f;
    const float content_h = std::max(40.0f, content_bottom - content_y - find_h);

    // 4. Firefox 136+ Revamped Sidebar (Scrollable Vertical Tabs + Fixed Tools).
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

    if (state.vertical_tabs) {
      const float tools_h = state.sidebar_expanded ? 46.0f : 152.0f;
      const float tools_top = height - tools_h;
      fVertTabsScroller.configure(
          sink, state, p, m, [&](tab_id id) { return favicon_for(id); }, 0.0f,
          content_y, std::max(0.0f, vert_w - 1.0f),
          std::max(40.0f, tools_top - content_y), true);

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
      fVertTabsScroller.configure(
          sink, state, p, m, [&](tab_id id) { return favicon_for(id); }, 0.0f,
          0.0f, 0.0f, 0.0f, false);
      fVertToolsSep.apply({.visible = false});
      fSideBookmarksBtn.apply({.visible = false});
      fSideHistoryBtn.apply({.visible = false});
      fSideTabsToggleBtn.apply({.visible = false});
      fSideSettingsBtn.apply({.visible = false});
    }

    // Secondary Sidebar Panel (Bookmarks or History) with scrollable list.
    const bool show_panel = state.active_sidebar_panel != sidebar_panel::none;
    const float panel_w = show_panel ? 256.0f : 0.0f;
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
      fSidebarPanel.configure(sink, state, p, m, panel_x, content_y + 43.0f,
                              panel_w - 1.0f,
                              std::max(40.0f, height - content_y - 43.0f),
                              true);
      left_chrome_w += panel_w;
    } else {
      fPanelHeading.apply({.visible = false});
      fPanelCloseBtn.apply({.visible = false});
      fPanelHeaderSep.apply({.visible = false});
      fSidebarPanel.configure(sink, state, p, m, 0.0f, 0.0f, 0.0f, 0.0f, false);
    }

    // 5. BrowserViewport (live Chromium/CEF OSR surface + native about: pages).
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
                                 !state.ext_menu_open &&
                                 state.active_ext_popup_uuid.empty() &&
                                 !state.context_menu.open() && !urlbar_active;
    bool got_new_frame = false;
    if (internal_view) {
      fViewport.apply({.visible = false});
    } else {
      // Tor/Mullvad-style viewport letterboxing (#14): quantize web viewport
      // dimensions to 200x100 px increments surrounded by neutral chrome bg.
      float web_x = vp_x;
      float web_y = content_y;
      float web_w = vp_w;
      float web_h = content_h;
      if (!state.is_android && state.prefs.fp_resist_fingerprinting &&
          state.prefs.fp_letterboxing && vp_w >= 400.0f &&
          content_h >= 200.0f) {
        const float lw = std::floor(vp_w / 200.0f) * 200.0f;
        const float lh = std::floor(content_h / 100.0f) * 100.0f;
        web_x = vp_x + std::floor((vp_w - lw) * 0.5f);
        web_y = content_y + std::floor((content_h - lh) * 0.5f);
        web_w = lw;
        web_h = lh;
      }
      got_new_frame = fViewport.sync_frame(
          eng, state.active_tab, state.active_cursor_type, can_consume_esc,
          state.engine_has_js, state.is_android && state.engine_has_js, web_x,
          web_y, web_w, web_h);
    }
    fAboutPage.configure(sink, state, p, m, active_url, vp_x, content_y, vp_w,
                         content_h, &fExtIcons);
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
    const float find_top = content_bottom - m.findbar_height;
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
      const float px =
          std::clamp(anchor_x, 8.0f, std::max(8.0f, width - pw - 8.0f));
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
                             state.tab_tray_open || state.ext_menu_open ||
                             state.page_actions_open ||
                             state.confirm_close_tabs_open ||
                             !state.active_ext_popup_uuid.empty() ||
                             state.context_menu.open() || urlbar_active;
    const bool only_urlbar_overlay =
        urlbar_active && !state.app_menu_open && !state.identity_popup_open &&
        !state.downloads_popup_open && !state.tab_tray_open &&
        !state.page_actions_open && !state.confirm_close_tabs_open &&
        !state.ext_menu_open && state.active_ext_popup_uuid.empty() &&
        !state.context_menu.open();
    const float shade_y =
        (only_urlbar_overlay && !mobile_bottom_ui)
            ? (nav_y + m.navbar_height)
            : 0.0f;
    const float shade_h =
        (only_urlbar_overlay && mobile_bottom_ui)
            ? std::max(0.0f, mobile_bar_y)
            : std::max(0.0f, height - shade_y);
    fDismissShade.configure(sink, close_popups{}, 0.0f, shade_y, width,
                            shade_h, any_overlay);

    // 10. Scrollable Popups (Site Identity, Downloads, Extensions, Live Ext Popup, Megabar, Context Menu, AppMenu, Mobile Tab Tray).
    const float popup_top =
        mobile_bottom_ui ? (safe_top + 8.0f) : (nav_y + m.navbar_height + 2.0f);
    const float popup_max_h =
        mobile_bottom_ui
            ? std::max(140.0f, mobile_bar_y - safe_top - 16.0f)
            : std::max(140.0f, height - popup_top - 12.0f);

    const float id_x =
        std::clamp(urlbar_x, 8.0f, std::max(8.0f, width - 368.0f - 8.0f));
    fIdentityPopup.configure(
        sink, state, active, p, m, internal_view, id_x,
        mobile_bottom_ui ? popup_top : (urlbar_y + m.urlbar_height + 4.0f),
        popup_max_h, state.identity_popup_open);

    const float dl_x = std::clamp(downloads_btn_x + m.button_size - 360.0f,
                                  8.0f, std::max(8.0f, width - 360.0f - 8.0f));
    fDownloadsPopup.configure(state, p, m, dl_x, popup_top, popup_max_h,
                              state.downloads_popup_open);

    const float ext_menu_x = std::clamp(ext_puzzle_x + m.button_size - 310.0f,
                                        8.0f, std::max(8.0f, width - 310.0f - 8.0f));
    fExtMenuPopup.configure(sink, state, p, m, ext_menu_x, popup_top,
                            popup_max_h, state.ext_menu_open);

    const float ext_pop_x = std::clamp(ext_puzzle_x + m.button_size - 384.0f,
                                       8.0f, std::max(8.0f, width - 384.0f - 8.0f));
    got_new_frame |= fExtPopupPanel.sync_popup(sink, eng, state, p, m,
                                               ext_pop_x, popup_top,
                                               popup_max_h);

    const bool show_megabar = urlbar_active && !state.app_menu_open &&
                              !state.tab_tray_open &&
                              !state.context_menu.open();
    fMegabarPopup.configure(
        sink, state, p, m, fUrlInput.plainText(), active_url, urlbar_x,
        mobile_bottom_ui ? popup_top : (urlbar_y + m.urlbar_height + 2.0f),
        urlbar_w, popup_max_h, show_megabar);

    fCtxPopup.configure(sink, state, active, p, m, can_back, can_forward,
                        bookmarked, width, height);

    const float menu_x = std::max(8.0f, width - 296.0f - 8.0f);
    fMenuPopup.configure(sink, state, p, m, zoom, menu_x, popup_top,
                         popup_max_h, state.app_menu_open);

    const float tray_w = std::min(420.0f, std::max(240.0f, width - 16.0f));
    const float tray_x = (width - tray_w) * 0.5f;
    fTabTrayPopup.configure(sink, state, p, m, tray_x, popup_top, tray_w,
                            popup_max_h, state.tab_tray_open);

    // 11. Photon Page Actions popup.
    if (state.page_actions_open) {
      const float pa_w = 248.0f;
      const float pa_h = 204.0f;
      const float pa_x = std::clamp(urlbar_x + urlbar_w - pa_w, 8.0f,
                                    std::max(8.0f, width - pa_w - 8.0f));
      const float pa_y =
          mobile_bottom_ui ? popup_top : (urlbar_y + m.urlbar_height + 4.0f);
      fPageActionsCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = pa_x,
           .y = pa_y,
           .width = pa_w,
           .height = pa_h,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = m.popup_radius,
           .background = p.popup_bg,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x55000000u, .offsetY = 4.0f},
           .visible = true});
      const float rw = pa_w - 12.0f;
      fPaCleanCopy.configure(sink, p, m, "Clean & Copy Link", "",
                             clean_copy_url{}, pa_x + 6.0f, pa_y + 8.0f, rw, 30.0f);
      fPaReader.configure(sink, p, m,
                          state.prefs.reader_mode ? "Exit Reader Mode"
                                                  : "Enter Reader Mode",
                          "Ctrl+Alt+R", toggle_reader_mode{}, pa_x + 6.0f,
                          pa_y + 39.0f, rw, 30.0f, state.prefs.reader_mode);
      fPaSource.configure(sink, p, m, "View Page Source", "Ctrl+U",
                          view_page_source{}, pa_x + 6.0f, pa_y + 70.0f, rw, 30.0f);
      fPaCert.configure(sink, p, m, "View TLS Certificate", "Ctrl+Shift+I",
                        open_about_certificate{}, pa_x + 6.0f, pa_y + 101.0f, rw, 30.0f);
      fPaBookmark.configure(sink, p, m,
                            bookmarked ? "Remove Bookmark" : "Bookmark This Page",
                            "Ctrl+D", toggle_bookmark{}, pa_x + 6.0f,
                            pa_y + 132.0f, rw, 30.0f, bookmarked);
      fPaPrivDash.configure(sink, p, m, "Privacy Dashboard", "Ctrl+Shift+P",
                            open_about_privacy{}, pa_x + 6.0f, pa_y + 163.0f,
                            rw, 30.0f);
    } else {
      fPageActionsCard.apply({.visible = false});
      fPaCleanCopy.apply({.visible = false});
      fPaReader.apply({.visible = false});
      fPaSource.apply({.visible = false});
      fPaCert.apply({.visible = false});
      fPaBookmark.apply({.visible = false});
      fPaPrivDash.apply({.visible = false});
    }

    // 12. Confirm Close Multiple Tabs modal dialog.
    if (state.confirm_close_tabs_open) {
      const float cw = std::min(400.0f, std::max(280.0f, width - 32.0f));
      const float ch = 152.0f;
      const float cx = (width - cw) * 0.5f;
      const float cy = std::max(40.0f, (height - ch) * 0.42f);
      fConfirmCloseCard.apply(
          {.anchor = scene::anchor::kTopLeft,
           .x = cx,
           .y = cy,
           .width = cw,
           .height = ch,
           .relativeSize = scene::axes::kNone,
           .cornerRadius = 10.0f,
           .background = p.popup_bg,
           .border = scene::Border{.colour = p.popup_border, .width = 1.0f},
           .shadow = scene::Shadow{.colour = 0x77000000u, .offsetY = 8.0f},
           .visible = true});
      std::size_t n_close = state.tabs.size();
      if (state.confirm_close_kind == 1) {
        n_close = 0;
        for (const auto &t : state.tabs) {
          if (t.id != state.confirm_close_keep_id && !t.pinned)
            ++n_close;
        }
      }
      fConfirmCloseTitle.setText("Close " + std::to_string(n_close) + " tabs?");
      fConfirmCloseTitle.setColour(p.text);
      fConfirmCloseTitle.apply({.anchor = scene::anchor::kTopLeft,
                                .x = cx + 20.0f,
                                .y = cy + 18.0f,
                                .maxWidth = cw - 40.0f,
                                .visible = true});
      fConfirmCloseBody.setText(
          "You are about to close " + std::to_string(n_close) +
          " tabs. Are you sure you want to continue?");
      fConfirmCloseBody.setColour(p.text_dim);
      fConfirmCloseBody.apply({.anchor = scene::anchor::kTopLeft,
                               .x = cx + 20.0f,
                               .y = cy + 50.0f,
                               .maxWidth = cw - 40.0f,
                               .visible = true});
      fConfirmCloseCancel.configure(
          sink, confirm_close_tabs_cancel{}, "Cancel", 12.5f,
          cx + cw - 216.0f, cy + ch - 46.0f, 92.0f, 32.0f, 6.0f,
          p.viewport_card_bg, p.button_hover_bg, p.text,
          scene::Border{.colour = p.popup_border, .width = 1.0f}, true);
      fConfirmCloseOk.configure(
          sink, confirm_close_tabs_ok{}, "Close tabs", 12.5f,
          cx + cw - 116.0f, cy + ch - 46.0f, 96.0f, 32.0f, 6.0f,
          p.button_checked_bg, p.close_hover_bg, p.privacy_danger,
          scene::Border{.colour = p.privacy_danger, .width = 1.0f}, true);
    } else {
      fConfirmCloseCard.apply({.visible = false});
      fConfirmCloseTitle.apply({.visible = false});
      fConfirmCloseBody.apply({.visible = false});
      fConfirmCloseCancel.apply({.visible = false});
      fConfirmCloseOk.apply({.visible = false});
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
    f(fHomeBtn);
    for (auto &eb : fExtBtns)
      f(eb);
    f(fExtPuzzleBtn);
    f(fDownloadsBtn);
    f(fSidebarBtn);
    f(fMenuBtn);
    f(fMobileBarSep);
    f(fMobileNewTabBtn);
    f(fMobileTabsBtn);

    f(fBookmarksBg);
    for (auto &bm : fBookmarkNodes)
      f(*bm);
    f(fChromeSep);

    f(fVertBg);
    f(fVertSep);
    f(fVertTabsScroller);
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
    f(fSidebarPanel);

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

    f(fIdentityPopup);
    f(fDownloadsPopup);
    f(fExtMenuPopup);
    f(fExtPopupPanel);
    f(fMegabarPopup);
    f(fCtxPopup);
    f(fMenuPopup);
    f(fTabTrayPopup);
    f(fPageActionsCard);
    f(fPaCleanCopy);
    f(fPaReader);
    f(fPaSource);
    f(fPaCert);
    f(fPaBookmark);
    f(fPaPrivDash);
    f(fConfirmCloseCard);
    f(fConfirmCloseTitle);
    f(fConfirmCloseBody);
    f(fConfirmCloseCancel);
    f(fConfirmCloseOk);
  }
};

} // namespace pb::ui
