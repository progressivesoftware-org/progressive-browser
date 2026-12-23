// SPDX-License-Identifier: AGPL-3.0-only
// pb.ui:icons: crisp 16x16 Firefox toolbar, tab, and window control shapes
// drawn in points centered at (0, 0) via skiff.nodes.icon.
export module pb.ui:icons;

import std;
import skiff.nodes.icon;

export namespace pb::ui::icons {

namespace nodes = skiff::nodes;
namespace marks = nodes::mark;
namespace steps = nodes::path_step;

using nodes::IconShape;

[[nodiscard]] inline IconShape back() {
  return {{{marks::line{6.0f, 0.0f, -6.0f, 0.0f}, 1.5f},
           {marks::line{-6.0f, 0.0f, -0.8f, -5.2f}, 1.5f},
           {marks::line{-6.0f, 0.0f, -0.8f, 5.2f}, 1.5f}}};
}

[[nodiscard]] inline IconShape forward() {
  return {{{marks::line{-6.0f, 0.0f, 6.0f, 0.0f}, 1.5f},
           {marks::line{6.0f, 0.0f, 0.8f, -5.2f}, 1.5f},
           {marks::line{6.0f, 0.0f, 0.8f, 5.2f}, 1.5f}}};
}

[[nodiscard]] inline IconShape reload() {
  return {{{marks::arc{-5.8f, -5.8f, 5.8f, 5.8f, 35.0f, 290.0f}, 1.5f},
           {marks::path{{steps::move{1.2f, -6.8f}, steps::line{5.8f, -4.6f},
                         steps::line{1.2f, -1.8f}}},
            1.5f}}};
}

[[nodiscard]] inline IconShape shield() {
  return {{{marks::path{{steps::move{0.0f, -6.8f}, steps::line{5.6f, -4.4f},
                         steps::line{5.2f, 1.0f},
                         steps::cubic{4.6f, 4.4f, 2.2f, 6.0f, 0.0f, 7.0f},
                         steps::cubic{-2.2f, 6.0f, -4.6f, 4.4f, -5.2f, 1.0f},
                         steps::line{-5.6f, -4.4f}, steps::close{}}},
            1.4f}}};
}

[[nodiscard]] inline IconShape lock() {
  return {{{marks::rect{-4.6f, -0.8f, 4.6f, 6.0f, 1.4f}, 1.4f},
           {marks::arc{-3.0f, -6.4f, 3.0f, 0.4f, 180.0f, 180.0f}, 1.4f}}};
}

[[nodiscard]] inline IconShape star(bool filled = false) {
  return {{{marks::path{{steps::move{0.0f, -6.6f}, steps::line{1.9f, -2.2f},
                         steps::line{6.6f, -1.7f}, steps::line{3.0f, 1.5f},
                         steps::line{4.1f, 6.2f}, steps::line{0.0f, 3.7f},
                         steps::line{-4.1f, 6.2f}, steps::line{-3.0f, 1.5f},
                         steps::line{-6.6f, -1.7f}, steps::line{-1.9f, -2.2f},
                         steps::close{}}},
            1.35f, filled}}};
}

[[nodiscard]] inline IconShape downloads() {
  return {{{marks::line{0.0f, -6.2f, 0.0f, 3.2f}, 1.5f},
           {marks::line{-3.8f, -0.4f, 0.0f, 3.4f}, 1.5f},
           {marks::line{3.8f, -0.4f, 0.0f, 3.4f}, 1.5f},
           {marks::line{-5.6f, 6.0f, 5.6f, 6.0f}, 1.5f}}};
}

[[nodiscard]] inline IconShape sidebar() {
  return {{{marks::rect{-6.4f, -5.4f, 6.4f, 5.4f, 1.6f}, 1.4f},
           {marks::line{-1.8f, -5.4f, -1.8f, 5.4f}, 1.4f}}};
}

[[nodiscard]] inline IconShape app_menu() {
  return {{{marks::line{-6.2f, -4.4f, 6.2f, -4.4f}, 1.5f},
           {marks::line{-6.2f, 0.0f, 6.2f, 0.0f}, 1.5f},
           {marks::line{-6.2f, 4.4f, 6.2f, 4.4f}, 1.5f}}};
}

[[nodiscard]] inline IconShape plus() {
  return {{{marks::line{-5.5f, 0.0f, 5.5f, 0.0f}, 1.5f},
           {marks::line{0.0f, -5.5f, 0.0f, 5.5f}, 1.5f}}};
}

[[nodiscard]] inline IconShape close_small() {
  return {{{marks::line{-3.6f, -3.6f, 3.6f, 3.6f}, 1.4f},
           {marks::line{-3.6f, 3.6f, 3.6f, -3.6f}, 1.4f}}};
}

[[nodiscard]] inline IconShape globe() {
  return {{{marks::circle{0.0f, 0.0f, 5.8f}, 1.3f},
           {marks::line{-5.6f, 0.0f, 5.6f, 0.0f}, 1.1f},
           {marks::arc{-2.6f, -5.8f, 2.6f, 5.8f, 0.0f, 360.0f}, 1.1f}}};
}

[[nodiscard]] inline IconShape bookmark_star_small() {
  return {{{marks::circle{0.0f, 0.0f, 4.2f}, 1.3f}}};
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
