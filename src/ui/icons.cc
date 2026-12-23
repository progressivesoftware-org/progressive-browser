// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:icons: official Mozilla Firefox MPL-2.0 SVG icon paths parsed natively
// in pure C++26 into skiff::nodes::IconShape centered around (0, 0).
// Upstream source: https://github.com/mozilla-firefox/firefox
// Revision: ea99c8e596d9ea298bab30943a18d7a01238ab69 (see THIRD_PARTY_NOTICES.md).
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
                                        float target_size = 15.0f) {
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
      shape.marks.push_back(nodes::Mark{marks::path{std::move(path_steps)}, 0.0f, true});
  }
  return shape;
}

} // namespace detail

// ---- Official Mozilla Firefox MPL-2.0 Proton icons (16x16 / 20x20 / 12x12) ----

[[nodiscard]] inline IconShape back() {
  return detail::from_svg(
      {"M6.69 2.25 1.22 7.72a.75.75 0 0 0 0 1.06l5.47 5.47 1.06-1.061L3.56 9H15V7.5H3.56l4.19-4.19-1.06-1.06z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape forward() {
  return detail::from_svg(
      {"M12.44 9H1V7.5h11.44L8.25 3.31l1.06-1.06 5.47 5.47a.75.75 0 0 1 0 1.06l-5.47 5.47-1.06-1.061L12.44 9z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape reload() {
  return detail::from_svg(
      {"M10.707 6 14.7 6l.3-.3 0-3.993a.5.5 0 0 0-.854-.354l-1.459 1.459A6.95 6.95 0 0 0 8 1C4.141 1 1 4.141 1 8s3.141 7 7 7a6.97 6.97 0 0 0 6.968-6.322.626.626 0 0 0-.562-.682.635.635 0 0 0-.682.562A5.726 5.726 0 0 1 8 13.75c-3.171 0-5.75-2.579-5.75-5.75S4.829 2.25 8 2.25a5.71 5.71 0 0 1 3.805 1.445l-1.451 1.451a.5.5 0 0 0 .353.854z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape shield() {
  return detail::from_svg(
      {"M10 20c-.466 0-.934-.115-1.354-.332-2.15-1.121-4.122-2.933-5.552-5.102-.709-1.073-1.206-2.368-1.478-3.85L.909 6.872a3.058 3.058 0 0 1 1.554-3.247L8.565.363a3.029 3.029 0 0 1 2.867-.004l6.102 3.323a3.05 3.05 0 0 1 1.557 3.254l-.705 3.792c-.271 1.473-.769 2.762-1.475 3.832-1.429 2.169-3.401 3.982-5.555 5.106A2.94 2.94 0 0 1 10 20zM9.515 1.556 2.845 5.13l-.507 1.238.754 4.077c.235 1.282.658 2.391 1.255 3.295 1.292 1.96 3.065 3.592 4.992 4.597l1.324 0c1.93-1.008 3.704-2.643 4.995-4.602.595-.902 1.017-2.006 1.252-3.28l.753-4.087-.61-1.239-6.559-3.572-.979 0z"},
      20.0f, 15.0f);
}

[[nodiscard]] inline IconShape lock() {
  return detail::from_svg(
      {"m12 7 0-3c0-2.206-1.794-4-4-4S4 1.794 4 4l0 3a2 2 0 0 0-2 2l0 5a2 2 0 0 0 2 2l8 0a2 2 0 0 0 2-2l0-5a2 2 0 0 0-2-2zM5.25 4c0-1.517 1.233-2.75 2.75-2.75S10.75 2.483 10.75 4l0 3-5.5 0 0-3zm7.5 10.15-.6.6-8.3 0-.6-.6 0-5.3.6-.6 8.3 0 .6.6 0 5.3z"},
      16.0f, 14.5f);
}

[[nodiscard]] inline IconShape star(bool filled = false) {
  if (filled) {
    return detail::from_svg(
        {"M3.475 9.824.615 7.449A1.207 1.207 0 0 1 .237 6.14a1.205 1.205 0 0 1 1.074-.835l3.697-.239.501-.375 1.364-3.427C7.059.8 7.501.5 8 .5s.941.3 1.127.763l0 .001 1.364 3.427.501.375 3.697.239c.498.032.92.36 1.074.835.155.476.006.99-.378 1.309L12.53 9.82l-.18.592.91 3.575c.123.485-.059.986-.463 1.279a1.213 1.213 0 0 1-1.36.045L8.31 13.334l-.621 0-3.126 1.977c-.426.266-.96.247-1.361-.045a1.205 1.205 0 0 1-.463-1.279l.908-3.566-.172-.597z"},
        16.0f, 15.0f);
  }
  return detail::from_svg(
      {"M4.185 15.499c-.336 0-.671-.104-.957-.313a1.62 1.62 0 0 1-.621-1.72l.86-3.375-2.68-2.226A1.618 1.618 0 0 1 .279 6.11a1.621 1.621 0 0 1 1.444-1.122l3.475-.225 1.288-3.237C6.735.903 7.329.5 8 .5s1.265.403 1.514 1.026l1.288 3.237 3.475.225a1.62 1.62 0 0 1 1.444 1.122 1.62 1.62 0 0 1-.509 1.757l-2.68 2.225.86 3.375a1.62 1.62 0 0 1-.621 1.72 1.618 1.618 0 0 1-1.828.059L8 13.385l-2.944 1.861a1.63 1.63 0 0 1-.871.253zM8 1.75a.365.365 0 0 0-.352.239L6.214 5.592l-.541.393-3.87.251a.366.366 0 0 0-.336.261.364.364 0 0 0 .119.407L4.57 9.383l.206.635-.958 3.758a.364.364 0 0 0 .145.399c.063.047.23.139.426.014l3.278-2.071.668 0 3.278 2.071a.365.365 0 0 0 .426-.014.367.367 0 0 0 .143-.4l-.958-3.758.206-.635 2.984-2.478a.364.364 0 0 0 .119-.408.367.367 0 0 0-.336-.261l-3.869-.251-.541-.393-1.435-3.603A.367.367 0 0 0 8 1.75z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape downloads() {
  return detail::from_svg(
      {"M8.25.625a.625.625 0 0 0-1.25 0l0 8.323-3.308-3.309a.626.626 0 0 0-.885.885L7.285 11l.681 0 4.477-4.476a.626.626 0 0 0-.885-.885L8.25 8.947l0-8.322z",
       "M12.25 15a2 2 0 0 0 2-2l0-1.375a.625.625 0 0 0-1.25 0l0 1.525-.6.6-9.55 0-.6-.6 0-1.525a.625.625 0 0 0-1.25 0L1 13a2 2 0 0 0 2 2l9.25 0z"},
      16.0f, 15.0f);
}

// Reversed inner pane winding of Firefox's sidebar-collapsed / sidebar-expanded
// so standard nonzero fill renders the exact cutout cleanly.
[[nodiscard]] inline IconShape sidebar(bool expanded = false) {
  if (expanded) {
    return detail::from_svg(
        {"M2 2C0.895786 2 0 2.89579 0 4V12C0 13.1042 0.895786 14 2 14H14C15.1042 14 16 13.1042 16 12V4C16 2.89579 15.1042 2 14 2H2ZM6 3.5H14C14.2758 3.5 14.5 3.72421 14.5 4V12C14.5 12.2758 14.2758 12.5 14 12.5H6V3.5Z"},
        16.0f, 15.0f);
  }
  return detail::from_svg(
      {"M2 2C0.895786 2 0 2.89579 0 4V12C0 13.1042 0.895786 14 2 14H14C15.1042 14 16 13.1042 16 12V4C16 2.89579 15.1042 2 14 2H2ZM4 3.5H14C14.2758 3.5 14.5 3.72421 14.5 4V12C14.5 12.2758 14.2758 12.5 14 12.5H4V3.5Z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape app_menu() {
  return detail::from_svg(
      {"m13.375 4.25-10.75 0a.625.625 0 0 1 0-1.25l10.75 0a.625.625 0 0 1 0 1.25z",
       "m13.375 8.25-10.75 0a.625.625 0 0 1 0-1.25l10.75 0a.625.625 0 0 1 0 1.25z",
       "m13.375 12.25-10.75 0a.625.625 0 0 1 0-1.25l10.75 0a.625.625 0 0 1 0 1.25z"},
      16.0f, 15.0f);
}

[[nodiscard]] inline IconShape plus() {
  return detail::from_svg(
      {"M6 2a.75.75 0 0 0-.75.75v2.5h-2.5a.75.75 0 0 0 0 1.5h2.5v2.5a.75.75 0 0 0 1.5 0v-2.5h2.5a.75.75 0 0 0 0-1.5h-2.5v-2.5A.75.75 0 0 0 6 2"},
      12.0f, 13.5f);
}

[[nodiscard]] inline IconShape minus() {
  return detail::from_svg(
      {"M2.75 5.25a.75.75 0 0 0 0 1.5h6.5a.75.75 0 0 0 0-1.5z"},
      12.0f, 12.0f);
}

[[nodiscard]] inline IconShape close_small() {
  return detail::from_svg(
      {"m9.108 7.776 4.709-4.709a.626.626 0 0 0-.884-.885L8.244 6.871l-.488 0-4.689-4.688a.625.625 0 1 0-.884.885L6.87 7.754l0 .491-4.687 4.687a.626.626 0 0 0 .884.885L7.754 9.13l.491 0 4.687 4.687a.627.627 0 0 0 .885 0 .626.626 0 0 0 0-.885L9.108 8.223l0-.447z"},
      16.0f, 10.0f);
}

[[nodiscard]] inline IconShape globe() {
  return detail::from_svg(
      {"M8 0.5a7.5 7.5 0 1 0 0 15 7.5 7.5 0 0 0 0-15zm2.447 1.75a6.255 6.255 0 0 1 3.756 5.125l-2.229 0A9.426 9.426 0 0 0 10.04 2.25l.407 0zm-2.049 0a8.211 8.211 0 0 1 2.321 5.125l-5.438 0A8.211 8.211 0 0 1 7.602 2.25l.796 0zm-2.846 0 .408 0a9.434 9.434 0 0 0-1.934 5.125l-2.229 0A6.254 6.254 0 0 1 5.552 2.25zm0 11.5a6.252 6.252 0 0 1-3.755-5.125l2.229 0A9.426 9.426 0 0 0 5.96 13.75l-.408 0zm2.05 0a8.211 8.211 0 0 1-2.321-5.125l5.437 0a8.211 8.211 0 0 1-2.321 5.125l-.795 0zm2.846 0-.409 0a9.418 9.418 0 0 0 1.934-5.125l2.229 0a6.253 6.253 0 0 1-3.754 5.125z"},
      16.0f, 14.0f);
}

[[nodiscard]] inline IconShape search_glass() {
  return detail::from_svg(
      {"m10.089 10.973 3.845 3.844a.62.62 0 0 0 .883-.001.625.625 0 0 0-.001-.884L10.983 10.1l.006-.427A5.5 5.5 0 1 0 1 6.5 5.5 5.5 0 0 0 6.5 12c1.189 0 2.288-.38 3.187-1.022l.402-.005zM6.5 10.75c-2.343 0-4.25-1.907-4.25-4.25S4.157 2.25 6.5 2.25s4.25 1.907 4.25 4.25-1.907 4.25-4.25 4.25z"},
      16.0f, 13.5f);
}

[[nodiscard]] inline IconShape arrow_up() {
  return detail::from_svg(
      {"m8.352 5.001 5.466 5.465a.623.623 0 0 1-.001.884.628.628 0 0 1-.885 0L7.999 6.416l-4.932 4.933a.626.626 0 0 1-.885-.885L7.648 5l.704.001z"},
      16.0f, 13.0f);
}

[[nodiscard]] inline IconShape arrow_down() {
  return detail::from_svg(
      {"m8.352 10.999 5.466-5.465a.623.623 0 0 0-.001-.884.628.628 0 0 0-.885 0L7.998 9.585l-4.93-4.934a.626.626 0 0 0-.885.885L7.648 11l.704-.001z"},
      16.0f, 13.0f);
}

[[nodiscard]] inline IconShape more() {
  return detail::from_svg(
      {"M3 7 1.5 7l-.5.5L1 9l.5.5 1.5 0 .5-.5 0-1.5z",
       "m8.75 7-1.5 0-.5.5 0 1.5.5.5 1.5 0 .5-.5 0-1.5z",
       "M14.5 7 13 7l-.5.5 0 1.5.5.5 1.5 0L15 9l0-1.5z"},
      16.0f, 14.0f);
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
