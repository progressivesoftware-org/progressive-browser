// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:icons: Progressive Browser clean-room vector icon geometry parsed
// natively in pure C++26 into skiff::nodes::IconShape centered around (0, 0).
// Every icon below is authored from scratch on a 16x16 optical grid under
// AGPL-3.0-only with zero third-party vector path derivatives.
export module pb.ui:icons;

import std;
import skiff.nodes.icon;

export namespace pb::ui::icons {

namespace nodes = skiff::nodes;
namespace marks = nodes::mark;
namespace steps = nodes::path_step;

using nodes::IconShape;

namespace detail {

struct svg_cursor {
  std::string_view src;
  std::size_t pos = 0;

  void skip_ws_comma() noexcept {
    while (pos < src.size()) {
      const char c = src[pos];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',')
        ++pos;
      else
        break;
    }
  }

  [[nodiscard]] bool has_number() noexcept {
    skip_ws_comma();
    if (pos >= src.size())
      return false;
    const char c = src[pos];
    return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.';
  }

  [[nodiscard]] bool next_float(float &out) noexcept {
    skip_ws_comma();
    if (pos >= src.size())
      return false;
    std::size_t i = pos;
    if (i < src.size() && (src[i] == '+' || src[i] == '-'))
      ++i;
    bool digits = false;
    while (i < src.size() && src[i] >= '0' && src[i] <= '9') {
      digits = true;
      ++i;
    }
    if (i < src.size() && src[i] == '.') {
      ++i;
      while (i < src.size() && src[i] >= '0' && src[i] <= '9') {
        digits = true;
        ++i;
      }
    }
    if (!digits)
      return false;
    if (i < src.size() && (src[i] == 'e' || src[i] == 'E')) {
      std::size_t j = i + 1;
      if (j < src.size() && (src[j] == '+' || src[j] == '-'))
        ++j;
      bool exp_digits = false;
      while (j < src.size() && src[j] >= '0' && src[j] <= '9') {
        exp_digits = true;
        ++j;
      }
      if (exp_digits)
        i = j;
    }
    double val = 0.0;
    const auto [ptr, ec] = std::from_chars(src.data() + pos, src.data() + i, val);
    if (ec != std::errc{})
      return false;
    pos = static_cast<std::size_t>(ptr - src.data());
    out = static_cast<float>(val);
    return true;
  }

  // SVG arc flags are single '0' or '1' digits that may omit trailing separators.
  [[nodiscard]] bool next_flag(bool &out) noexcept {
    skip_ws_comma();
    if (pos >= src.size())
      return false;
    if (src[pos] == '0') {
      out = false;
      ++pos;
      return true;
    }
    if (src[pos] == '1') {
      out = true;
      ++pos;
      return true;
    }
    return false;
  }
};

// W3C SVG 1.1 Implementation Notes F.6.5/F.6.6: convert an elliptical arc into
// cubic Bezier segments <= 90 degrees each.
inline void emit_arc(std::vector<nodes::PathStep> &out, float x1, float y1,
                     float rx_in, float ry_in, float x_rot_deg, bool large_arc,
                     bool sweep, float x2, float y2, float cx_off, float cy_off,
                     float scale) {
  const auto tx = [&](float x) { return (x - cx_off) * scale; };
  const auto ty = [&](float y) { return (y - cy_off) * scale; };

  if (std::fabs(x1 - x2) < 1e-6f && std::fabs(y1 - y2) < 1e-6f)
    return;
  double rx = std::fabs(static_cast<double>(rx_in));
  double ry = std::fabs(static_cast<double>(ry_in));
  if (rx < 1e-6 || ry < 1e-6) {
    out.push_back(steps::line{tx(x2), ty(y2)});
    return;
  }

  constexpr double pi = 3.14159265358979323846;
  const double phi = static_cast<double>(x_rot_deg) * pi / 180.0;
  const double cos_phi = std::cos(phi);
  const double sin_phi = std::sin(phi);

  const double dx2 = (static_cast<double>(x1) - static_cast<double>(x2)) * 0.5;
  const double dy2 = (static_cast<double>(y1) - static_cast<double>(y2)) * 0.5;
  const double x1p = cos_phi * dx2 + sin_phi * dy2;
  const double y1p = -sin_phi * dx2 + cos_phi * dy2;

  double rx_sq = rx * rx;
  double ry_sq = ry * ry;
  const double x1p_sq = x1p * x1p;
  const double y1p_sq = y1p * y1p;
  const double lambda = x1p_sq / rx_sq + y1p_sq / ry_sq;
  if (lambda > 1.0) {
    const double s = std::sqrt(lambda);
    rx *= s;
    ry *= s;
    rx_sq = rx * rx;
    ry_sq = ry * ry;
  }

  const double num = std::max(0.0, rx_sq * ry_sq - rx_sq * y1p_sq - ry_sq * x1p_sq);
  const double den = rx_sq * y1p_sq + ry_sq * x1p_sq;
  const double coef = (large_arc == sweep ? -1.0 : 1.0) * std::sqrt(num / std::max(den, 1e-18));
  const double cxp = coef * (rx * y1p / ry);
  const double cyp = coef * (-ry * x1p / rx);

  const double cx = cos_phi * cxp - sin_phi * cyp + (x1 + x2) * 0.5;
  const double cy = sin_phi * cxp + cos_phi * cyp + (y1 + y2) * 0.5;

  const auto vec_angle = [](double ux, double uy, double vx, double vy) {
    const double dot = ux * vx + uy * vy;
    const double len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
    const double clamped = std::clamp(dot / std::max(len, 1e-18), -1.0, 1.0);
    double ang = std::acos(clamped);
    if (ux * vy - uy * vx < 0.0)
      ang = -ang;
    return ang;
  };

  const double ux = (x1p - cxp) / rx;
  const double uy = (y1p - cyp) / ry;
  const double vx = (-x1p - cxp) / rx;
  const double vy = (-y1p - cyp) / ry;

  double theta1 = vec_angle(1.0, 0.0, ux, uy);
  double dtheta = vec_angle(ux, uy, vx, vy);
  if (!sweep && dtheta > 0.0)
    dtheta -= 2.0 * pi;
  else if (sweep && dtheta < 0.0)
    dtheta += 2.0 * pi;

  const int segs = std::max(1, static_cast<int>(std::ceil(std::fabs(dtheta) / (pi * 0.5))));
  const double delta = dtheta / static_cast<double>(segs);
  const double alpha = (4.0 / 3.0) * std::tan(delta * 0.25);

  for (int s = 0; s < segs; ++s) {
    const double t1 = theta1 + static_cast<double>(s) * delta;
    const double t2 = t1 + delta;
    const double ct1 = std::cos(t1), st1 = std::sin(t1);
    const double ct2 = std::cos(t2), st2 = std::sin(t2);

    const double p1x = ct1 - alpha * st1;
    const double p1y = st1 + alpha * ct1;
    const double p2x = ct2 + alpha * st2;
    const double p2y = st2 - alpha * ct2;

    const auto map_pt = [&](double ex, double ey) -> std::pair<float, float> {
      const double x = cos_phi * (rx * ex) - sin_phi * (ry * ey) + cx;
      const double y = sin_phi * (rx * ex) + cos_phi * (ry * ey) + cy;
      return {tx(static_cast<float>(x)), ty(static_cast<float>(y))};
    };
    const auto [c1x, c1y] = map_pt(p1x, p1y);
    const auto [c2x, c2y] = map_pt(p2x, p2y);
    const auto [ex, ey] = map_pt(ct2, st2);
    out.push_back(steps::cubic{c1x, c1y, c2x, c2y, ex, ey});
  }
}

[[nodiscard]] inline IconShape from_svg(std::initializer_list<std::string_view> ds,
                                        float viewbox = 16.0f,
                                        float target_size = 15.0f,
                                        float stroke_width = 0.0f) {
  const float half = viewbox * 0.5f;
  const float scale = target_size / viewbox;
  const auto tx = [&](float x) { return (x - half) * scale; };
  const auto ty = [&](float y) { return (y - half) * scale; };

  IconShape shape{};
  for (const std::string_view d : ds) {
    std::vector<nodes::PathStep> path_steps;
    svg_cursor cur{d};
    char cmd = 0;
    char prev_cmd = 0;
    float cx = 0.0f, cy = 0.0f;
    float sx = 0.0f, sy = 0.0f;
    float last_ctrl_x = 0.0f, last_ctrl_y = 0.0f;

    while (true) {
      cur.skip_ws_comma();
      if (cur.pos >= cur.src.size())
        break;
      const char ch = cur.src[cur.pos];
      if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
        cmd = ch;
        ++cur.pos;
      } else if (cmd == 0) {
        break;
      }

      const bool rel = (cmd >= 'a' && cmd <= 'z');
      const char upper = rel ? static_cast<char>(cmd - 'a' + 'A') : cmd;

      if (upper == 'Z') {
        path_steps.push_back(steps::close{});
        cx = sx;
        cy = sy;
        prev_cmd = upper;
        continue;
      }

      if (upper == 'M') {
        float x = 0.0f, y = 0.0f;
        if (!cur.next_float(x) || !cur.next_float(y))
          break;
        cx = rel ? cx + x : x;
        cy = rel ? cy + y : y;
        sx = cx;
        sy = cy;
        path_steps.push_back(steps::move{tx(cx), ty(cy)});
        prev_cmd = 'M';
        cmd = rel ? 'l' : 'L';
      } else if (upper == 'L') {
        float x = 0.0f, y = 0.0f;
        if (!cur.next_float(x) || !cur.next_float(y))
          break;
        cx = rel ? cx + x : x;
        cy = rel ? cy + y : y;
        path_steps.push_back(steps::line{tx(cx), ty(cy)});
        prev_cmd = 'L';
      } else if (upper == 'H') {
        float x = 0.0f;
        if (!cur.next_float(x))
          break;
        cx = rel ? cx + x : x;
        path_steps.push_back(steps::line{tx(cx), ty(cy)});
        prev_cmd = 'H';
      } else if (upper == 'V') {
        float y = 0.0f;
        if (!cur.next_float(y))
          break;
        cy = rel ? cy + y : y;
        path_steps.push_back(steps::line{tx(cx), ty(cy)});
        prev_cmd = 'V';
      } else if (upper == 'C') {
        float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f, x = 0.0f, y = 0.0f;
        if (!cur.next_float(x1) || !cur.next_float(y1) ||
            !cur.next_float(x2) || !cur.next_float(y2) ||
            !cur.next_float(x) || !cur.next_float(y))
          break;
        if (rel) {
          x1 += cx; y1 += cy;
          x2 += cx; y2 += cy;
          x += cx;  y += cy;
        }
        path_steps.push_back(steps::cubic{tx(x1), ty(y1), tx(x2), ty(y2), tx(x), ty(y)});
        last_ctrl_x = x2;
        last_ctrl_y = y2;
        cx = x;
        cy = y;
        prev_cmd = 'C';
      } else if (upper == 'S') {
        float x2 = 0.0f, y2 = 0.0f, x = 0.0f, y = 0.0f;
        if (!cur.next_float(x2) || !cur.next_float(y2) ||
            !cur.next_float(x) || !cur.next_float(y))
          break;
        const float x1 = (prev_cmd == 'C' || prev_cmd == 'S') ? (2.0f * cx - last_ctrl_x) : cx;
        const float y1 = (prev_cmd == 'C' || prev_cmd == 'S') ? (2.0f * cy - last_ctrl_y) : cy;
        if (rel) {
          x2 += cx; y2 += cy;
          x += cx;  y += cy;
        }
        path_steps.push_back(steps::cubic{tx(x1), ty(y1), tx(x2), ty(y2), tx(x), ty(y)});
        last_ctrl_x = x2;
        last_ctrl_y = y2;
        cx = x;
        cy = y;
        prev_cmd = 'S';
      } else if (upper == 'Q') {
        float qx = 0.0f, qy = 0.0f, x = 0.0f, y = 0.0f;
        if (!cur.next_float(qx) || !cur.next_float(qy) ||
            !cur.next_float(x) || !cur.next_float(y))
          break;
        if (rel) {
          qx += cx; qy += cy;
          x += cx;  y += cy;
        }
        const float c1x = cx + (2.0f / 3.0f) * (qx - cx);
        const float c1y = cy + (2.0f / 3.0f) * (qy - cy);
        const float c2x = x + (2.0f / 3.0f) * (qx - x);
        const float c2y = y + (2.0f / 3.0f) * (qy - y);
        path_steps.push_back(steps::cubic{tx(c1x), ty(c1y), tx(c2x), ty(c2y), tx(x), ty(y)});
        last_ctrl_x = qx;
        last_ctrl_y = qy;
        cx = x;
        cy = y;
        prev_cmd = 'Q';
      } else if (upper == 'T') {
        float x = 0.0f, y = 0.0f;
        if (!cur.next_float(x) || !cur.next_float(y))
          break;
        const float qx = (prev_cmd == 'Q' || prev_cmd == 'T') ? (2.0f * cx - last_ctrl_x) : cx;
        const float qy = (prev_cmd == 'Q' || prev_cmd == 'T') ? (2.0f * cy - last_ctrl_y) : cy;
        if (rel) {
          x += cx;
          y += cy;
        }
        const float c1x = cx + (2.0f / 3.0f) * (qx - cx);
        const float c1y = cy + (2.0f / 3.0f) * (qy - cy);
        const float c2x = x + (2.0f / 3.0f) * (qx - x);
        const float c2y = y + (2.0f / 3.0f) * (qy - y);
        path_steps.push_back(steps::cubic{tx(c1x), ty(c1y), tx(c2x), ty(c2y), tx(x), ty(y)});
        last_ctrl_x = qx;
        last_ctrl_y = qy;
        cx = x;
        cy = y;
        prev_cmd = 'T';
      } else if (upper == 'A') {
        float rx = 0.0f, ry = 0.0f, rot = 0.0f, x = 0.0f, y = 0.0f;
        bool large_arc = false, sweep = false;
        if (!cur.next_float(rx) || !cur.next_float(ry) || !cur.next_float(rot) ||
            !cur.next_flag(large_arc) || !cur.next_flag(sweep) ||
            !cur.next_float(x) || !cur.next_float(y))
          break;
        if (rel) {
          x += cx;
          y += cy;
        }
        emit_arc(path_steps, cx, cy, rx, ry, rot, large_arc, sweep, x, y, half,
                 half, scale);
        cx = x;
        cy = y;
        prev_cmd = 'A';
      } else {
        break;
      }
    }
    if (!path_steps.empty())
      shape.marks.push_back(nodes::Mark{marks::path{std::move(path_steps)},
                                        stroke_width, stroke_width <= 0.0f});
  }
  return shape;
}

[[nodiscard]] inline IconShape
from_svg_stroke(std::initializer_list<std::string_view> ds,
                float stroke_width = 1.5f, float viewbox = 16.0f,
                float target = 15.0f) {
  return from_svg(ds, viewbox, target, stroke_width);
}

} // namespace detail

// ---- Progressive Browser Clean-Room AGPL-3.0-only Icon Set (16x16 grid) ----

[[nodiscard]] inline IconShape back(bool nova = false) {
  const float w = nova ? 1.75f : 1.5f;
  return detail::from_svg_stroke(
      {"M13.25 8H3.1", "M7.4 3.5L2.9 8L7.4 12.5"}, w, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape forward(bool nova = false) {
  const float w = nova ? 1.75f : 1.5f;
  return detail::from_svg_stroke(
      {"M2.75 8H12.9", "M8.6 3.5L13.1 8L8.6 12.5"}, w, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape reload(bool nova = false) {
  const float w = nova ? 1.7f : 1.5f;
  return detail::from_svg_stroke(
      {"M13.2 7.2A5.3 5.3 0 1 0 12.5 11.2",
       "M13.4 3.1V7.3H9.2"},
      w, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape shield() {
  return detail::from_svg_stroke(
      {"M8 1.5L13.6 3.7V7.7C13.6 11.2 11.2 13.7 8 14.8C4.8 13.7 2.4 11.2 2.4 7.7V3.7L8 1.5Z",
       "M8 4.4V12.0"},
      1.5f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape lock() {
  return detail::from_svg_stroke(
      {"M5.1 7.2V5.0A2.9 2.9 0 0 1 10.9 5.0V7.2",
       "M3.6 7.2H12.4A1.2 1.2 0 0 1 13.6 8.4V13.2A1.2 1.2 0 0 1 12.4 14.4H3.6A1.2 1.2 0 0 1 2.4 13.2V8.4A1.2 1.2 0 0 1 3.6 7.2Z",
       "M8 10.1V11.8"},
      1.5f, 16.0f, 14.5f);
}

[[nodiscard]] inline IconShape star(bool filled = false, bool nova = false) {
  const char *p =
      "M8 1.6L9.95 5.65L14.4 6.25L11.15 9.35L11.95 13.8L8 11.65L4.05 13.8L4.85 9.35L1.6 6.25L6.05 5.65Z";
  if (filled) {
    return detail::from_svg({p}, 16.0f, nova ? 15.2f : 15.0f);
  }
  return detail::from_svg_stroke({p}, nova ? 1.6f : 1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape downloads() {
  return detail::from_svg_stroke(
      {"M8 2.1V10.6",
       "M4.6 7.3L8 10.8L11.4 7.3",
       "M2.6 11.8V13.2A1.0 1.0 0 0 0 3.6 14.2H12.4A1.0 1.0 0 0 0 13.4 13.2V11.8"},
      1.5f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape sidebar(bool expanded = false) {
  if (expanded) {
    IconShape s = detail::from_svg_stroke(
        {"M2.2 3.0H13.8A1.2 1.2 0 0 1 15.0 4.2V11.8A1.2 1.2 0 0 1 13.8 13.0H2.2A1.2 1.2 0 0 1 1.0 11.8V4.2A1.2 1.2 0 0 1 2.2 3.0Z",
         "M5.8 3.2V12.8"},
        1.45f, 16.0f, 15.0f);
    IconShape fill = detail::from_svg({"M1.6 3.6H5.6V12.4H1.6Z"}, 16.0f, 15.0f);
    for (auto &m : fill.marks)
      s.marks.push_back(std::move(m));
    return s;
  }
  return detail::from_svg_stroke(
      {"M2.2 3.0H13.8A1.2 1.2 0 0 1 15.0 4.2V11.8A1.2 1.2 0 0 1 13.8 13.0H2.2A1.2 1.2 0 0 1 1.0 11.8V4.2A1.2 1.2 0 0 1 2.2 3.0Z",
       "M5.2 3.2V12.8"},
      1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape app_menu(bool nova = false) {
  const float w = nova ? 1.75f : 1.5f;
  return detail::from_svg_stroke(
      {"M2.5 4.2H13.5", "M2.5 8.0H13.5", "M2.5 11.8H13.5"}, w, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape pin() {
  return detail::from_svg_stroke(
      {"M6.2 2.4L13.6 9.8",
       "M9.4 5.6L5.5 9.5L4.3 11.7L6.5 10.5L10.4 6.6",
       "M5.4 10.6L2.2 13.8"},
      1.45f, 16.0f, 13.5f);
}

[[nodiscard]] inline IconShape history() {
  return detail::from_svg_stroke(
      {"M8 1.9A6.1 6.1 0 1 0 14.1 8A6.1 6.1 0 0 0 8 1.9Z",
       "M8 4.4V8.2L10.7 9.8"},
      1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape bookmarks_icon() {
  return detail::from_svg_stroke(
      {"M3.6 2.0H12.4A1.0 1.0 0 0 1 13.4 3.0V14.0L8.0 10.6L2.6 14.0V3.0A1.0 1.0 0 0 1 3.6 2.0Z"},
      1.5f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape tabs_icon() {
  return detail::from_svg_stroke(
      {"M2.4 3.2H13.6A1.2 1.2 0 0 1 14.8 4.4V11.6A1.2 1.2 0 0 1 13.6 12.8H2.4A1.2 1.2 0 0 1 1.2 11.6V4.4A1.2 1.2 0 0 1 2.4 3.2Z",
       "M1.8 6.4H14.2"},
      1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape settings() {
  return detail::from_svg_stroke(
      {"M8 5.6A2.4 2.4 0 1 0 10.4 8A2.4 2.4 0 0 0 8 5.6Z",
       "M8 2.2A5.8 5.8 0 1 0 13.8 8A5.8 5.8 0 0 0 8 2.2Z",
       "M8 0.9V2.4", "M8 13.6V15.1",
       "M0.9 8H2.4", "M13.6 8H15.1",
       "M3.0 3.0L4.1 4.1", "M11.9 11.9L13.0 13.0",
       "M13.0 3.0L11.9 4.1", "M4.1 11.9L3.0 13.0"},
      1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape arrow_left(bool nova = false) {
  return detail::from_svg_stroke(
      {"M10.2 3.2L5.4 8.0L10.2 12.8"}, nova ? 1.75f : 1.5f, 16.0f, 13.0f);
}

[[nodiscard]] inline IconShape arrow_right(bool nova = false) {
  return detail::from_svg_stroke(
      {"M5.8 3.2L10.6 8.0L5.8 12.8"}, nova ? 1.75f : 1.5f, 16.0f, 13.0f);
}

[[nodiscard]] inline IconShape plus() {
  return detail::from_svg_stroke(
      {"M8 2.8V13.2", "M2.8 8H13.2"}, 1.6f, 16.0f, 13.5f);
}

[[nodiscard]] inline IconShape minus() {
  return detail::from_svg_stroke({"M3.0 8H13.0"}, 1.6f, 16.0f, 12.0f);
}

[[nodiscard]] inline IconShape close_small() {
  return detail::from_svg_stroke(
      {"M3.6 3.6L12.4 12.4", "M12.4 3.6L3.6 12.4"}, 1.6f, 16.0f, 10.0f);
}

[[nodiscard]] inline IconShape globe() {
  return detail::from_svg_stroke(
      {"M8 1.6A6.4 6.4 0 1 0 14.4 8A6.4 6.4 0 0 0 8 1.6Z",
       "M8 1.6A3.2 6.4 0 0 0 8 14.4A3.2 6.4 0 0 0 8 1.6Z",
       "M1.8 8H14.2",
       "M2.8 4.8H13.2",
       "M2.8 11.2H13.2"},
      1.3f, 16.0f, 14.0f);
}

[[nodiscard]] inline IconShape search_glass() {
  return detail::from_svg_stroke(
      {"M6.8 2.1A4.7 4.7 0 1 0 11.5 6.8A4.7 4.7 0 0 0 6.8 2.1Z",
       "M10.4 10.4L14.1 14.1"},
      1.55f, 16.0f, 13.5f);
}

[[nodiscard]] inline IconShape arrow_up() {
  return detail::from_svg_stroke(
      {"M3.4 10.2L8.0 5.6L12.6 10.2"}, 1.55f, 16.0f, 13.0f);
}

[[nodiscard]] inline IconShape arrow_down() {
  return detail::from_svg_stroke(
      {"M3.4 5.8L8.0 10.4L12.6 5.8"}, 1.55f, 16.0f, 13.0f);
}

[[nodiscard]] inline IconShape more() {
  return detail::from_svg(
      {"M3.0 6.8A1.2 1.2 0 1 0 3.0 9.2A1.2 1.2 0 1 0 3.0 6.8Z",
       "M8.0 6.8A1.2 1.2 0 1 0 8.0 9.2A1.2 1.2 0 1 0 8.0 6.8Z",
       "M13.0 6.8A1.2 1.2 0 1 0 13.0 9.2A1.2 1.2 0 1 0 13.0 6.8Z"},
      16.0f, 14.0f);
}

[[nodiscard]] inline IconShape checkmark() {
  return detail::from_svg_stroke(
      {"M2.8 8.2L6.3 11.7L13.4 4.3"}, 1.75f, 16.0f, 11.5f);
}

[[nodiscard]] inline IconShape home() {
  return detail::from_svg_stroke(
      {"M2.0 7.6L8.0 2.2L14.0 7.6",
       "M3.8 6.6V13.4H12.2V6.6",
       "M6.6 13.4V9.6H9.4V13.4"},
      1.45f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape extension() {
  return detail::from_svg_stroke(
      {"M6.4 3.4V2.4A1.4 1.4 0 0 1 9.2 2.4V3.4H12.2A1.0 1.0 0 0 1 13.2 4.4V7.0H14.1A1.4 1.4 0 0 1 14.1 9.8H13.2V12.6A1.0 1.0 0 0 1 12.2 13.6H3.8A1.0 1.0 0 0 1 2.8 12.6V9.8H3.8A1.3 1.3 0 0 0 3.8 7.2H2.8V4.4A1.0 1.0 0 0 1 3.8 3.4H6.4Z"},
      1.4f, 16.0f, 15.0f);
}

// ---- Additional FOSS & Privacy Enthusiast Icons (AGPL-3.0-only) ----

// Mullvad/Tor-inspired "New Identity / Burn Session" icon.
[[nodiscard]] inline IconShape burn_identity() {
  return detail::from_svg_stroke(
      {"M8.2 1.8C10.8 4.4 12.8 6.8 12.8 9.6A4.8 4.8 0 0 1 3.2 9.6C3.2 7.5 4.4 5.9 5.8 4.6C5.9 6.3 6.9 7.1 7.8 7.1C8.8 7.1 8.4 4.2 8.2 1.8Z",
       "M8.0 12.6A1.8 1.8 0 0 1 6.3 10.6"},
      1.45f, 16.0f, 15.0f);
}

// Distraction-free Reader Mode icon.
[[nodiscard]] inline IconShape reader_mode() {
  return detail::from_svg_stroke(
      {"M2.4 2.4H13.6A1.0 1.0 0 0 1 14.6 3.4V12.6A1.0 1.0 0 0 1 13.6 13.6H2.4A1.0 1.0 0 0 1 1.4 12.6V3.4A1.0 1.0 0 0 1 2.4 2.4Z",
       "M4.2 5.4H11.8", "M4.2 8.0H11.8", "M4.2 10.6H9.2"},
      1.4f, 16.0f, 15.0f);
}

// GNU LibreJS free-software script shield ({} glyph).
[[nodiscard]] inline IconShape librejs() {
  return detail::from_svg_stroke(
      {"M6.0 2.8C4.4 2.8 4.2 3.8 4.2 5.2C4.2 6.8 3.6 7.7 2.4 8.0C3.6 8.3 4.2 9.2 4.2 10.8C4.2 12.2 4.4 13.2 6.0 13.2",
       "M10.0 2.8C11.6 2.8 11.8 3.8 11.8 5.2C11.8 6.8 12.4 7.7 13.6 8.0C12.4 8.3 11.8 9.2 11.8 10.8C11.8 12.2 11.6 13.2 10.0 13.2"},
      1.55f, 16.0f, 15.0f);
}

// TLS Certificate seal / ribbon icon.
[[nodiscard]] inline IconShape certificate() {
  return detail::from_svg_stroke(
      {"M8.0 2.2A4.0 4.0 0 1 0 12.0 6.2A4.0 4.0 0 0 0 8.0 2.2Z",
       "M5.8 9.6L4.6 14.4L8.0 12.6L11.4 14.4L10.2 9.6"},
      1.45f, 16.0f, 15.0f);
}

// Tor / Onion Proxy concentric layers icon.
[[nodiscard]] inline IconShape proxy_onion() {
  return detail::from_svg_stroke(
      {"M8.0 2.2V3.8",
       "M8.0 3.8C11.2 4.2 13.4 6.6 13.4 9.5A5.4 5.4 0 0 1 2.6 9.5C2.6 6.6 4.8 4.2 8.0 3.8Z",
       "M8.0 6.2A3.2 3.2 0 1 0 11.2 9.4A3.2 3.2 0 0 0 8.0 6.2Z"},
      1.4f, 16.0f, 15.0f);
}

// Anti-fingerprinting concentric ridge icon.
[[nodiscard]] inline IconShape fingerprint() {
  return detail::from_svg_stroke(
      {"M3.4 7.4A4.8 4.8 0 0 1 12.6 7.4",
       "M5.0 8.4A3.1 3.1 0 0 1 11.0 8.4C11.0 11.0 10.4 12.8 9.4 14.0",
       "M6.8 9.0C6.8 11.2 6.3 12.8 5.2 14.0",
       "M8.8 9.2C8.8 11.4 8.2 13.0 7.4 14.2"},
      1.4f, 16.0f, 15.0f);
}

// View Page Source </> icon.
[[nodiscard]] inline IconShape source_code() {
  return detail::from_svg_stroke(
      {"M5.4 4.2L2.0 8.0L5.4 11.8",
       "M10.6 4.2L14.0 8.0L10.6 11.8",
       "M9.2 3.0L6.8 13.0"},
      1.5f, 16.0f, 15.0f);
}

// Clear / Sweep site data icon.
[[nodiscard]] inline IconShape trash_sweep() {
  return detail::from_svg_stroke(
      {"M2.6 4.2H13.4",
       "M5.8 4.2V2.6H10.2V4.2",
       "M4.2 4.2L4.9 13.4H11.1L11.8 4.2",
       "M6.8 6.8V11.2",
       "M9.2 6.8V11.2"},
      1.4f, 16.0f, 15.0f);
}

[[nodiscard]] inline IconShape win_minimize() {
  return {{{marks::line{-4.5f, 0.5f, 4.5f, 0.5f}, 1.25f}}};
}

[[nodiscard]] inline IconShape win_maximize() {
  return {{{marks::rect{-4.4f, -4.4f, 4.4f, 4.4f, 0.8f}, 1.25f}}};
}

[[nodiscard]] inline IconShape win_close() {
  return {{{marks::line{-4.4f, -4.4f, 4.4f, 4.4f}, 1.35f},
           {marks::line{-4.4f, 4.4f, 4.4f, -4.4f}, 1.35f}}};
}

} // namespace pb::ui::icons
