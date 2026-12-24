// SPDX-License-Identifier: AGPL-3.0-only
// main.cc: parses CLI options at the boundary and hands the program to the
// platform window host.
import std;
import skiff.platform.window;
import skiff.platform.events;
import pb.core;
import pb.platform.drawn;
import pb.platform.kept;
import pb.app.program;

int pb_run(pb::app::program &one, const skiff::platform::window::options &how,
           const skiff::platform::events::kinds &kinds);

namespace {

[[nodiscard]] std::optional<int> parse_positive_int(std::string_view text) {
  int value = 0;
  const auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || end != text.data() + text.size() || value <= 0)
    return std::nullopt;
  return value;
}

[[nodiscard]] pb::app::launch_options parse_args(int argc, char **argv) {
  pb::app::launch_options opts{};
  opts.argc = argc;
  opts.argv = argv;
#if defined(__ANDROID__)
  opts.width = 412;
  opts.height = 915;
  opts.density = pb::ui_density::touch;
#endif
#ifdef PB_FORCE_SOFTWARE
  opts.force_software = true;
#endif
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--light") {
      opts.scheme = pb::color_scheme::light;
    } else if (arg == "--dark") {
      opts.scheme = pb::color_scheme::dark;
    } else if (arg == "--compact") {
      opts.density = pb::ui_density::compact;
    } else if (arg == "--touch") {
      opts.density = pb::ui_density::touch;
    } else if (arg == "--normal-density") {
      opts.density = pb::ui_density::normal;
    } else if (arg == "--software") {
      opts.force_software = true;
    } else if (arg == "--gpu") {
      opts.force_gpu = true;
    } else if (arg == "--ephemeral") {
      opts.ephemeral = true;
    } else if (arg.starts_with("--profile=")) {
      opts.profile_dir = std::string(arg.substr(10));
    } else if (arg == "--menu") {
      opts.open_menu = true;
    } else if (arg == "--identity") {
      opts.open_identity = true;
    } else if (arg == "--downloads") {
      opts.open_downloads = true;
    } else if (arg == "--find") {
      opts.open_find = true;
    } else if (arg == "--sidebar") {
      opts.open_sidebar = true;
    } else if (arg == "--vertical-tabs") {
      opts.vertical_tabs = true;
    } else if (arg == "--horizontal-tabs") {
      opts.vertical_tabs = false;
    } else if (arg == "--collapsed-rail") {
      opts.vertical_tabs = true;
      opts.sidebar_expanded = false;
    } else if (arg == "--urlbar") {
      opts.open_urlbar = true;
    } else if (arg == "--tab-menu") {
      opts.open_tab_menu = true;
    } else if (arg == "--pin-first") {
      opts.pin_first = true;
    } else if (arg.starts_with("--prefs-section=")) {
      opts.prefs_section = std::string(arg.substr(16));
    } else if (arg.starts_with("--prefs-dialog=")) {
      opts.prefs_dialog_init = pb::prefs_dialog_of(arg.substr(15));
    } else if (arg.starts_with("--sidebar-panel=")) {
      const std::string_view p = arg.substr(16);
      if (p == "bookmarks")
        opts.sidebar_panel_init = pb::sidebar_panel::bookmarks;
      else if (p == "history")
        opts.sidebar_panel_init = pb::sidebar_panel::history;
    } else if (arg.starts_with("--tab-preview=")) {
      if (const auto parsed = parse_positive_int(arg.substr(14)))
        opts.preview_tab_index = *parsed;
    } else if (arg.starts_with("--era=")) {
      if (const auto parsed = pb::era_of(arg.substr(6)))
        opts.era = *parsed;
    } else if (arg.starts_with("--url=")) {
      opts.initial_url = std::string(arg.substr(6));
    } else if (arg.starts_with("--install-extension=")) {
      opts.install_extensions.emplace_back(arg.substr(20));
    } else if (arg.starts_with("--width=")) {
      if (const auto parsed = parse_positive_int(arg.substr(8)))
        opts.width = *parsed;
    } else if (arg.starts_with("--height=")) {
      if (const auto parsed = parse_positive_int(arg.substr(9)))
        opts.height = *parsed;
    }
  }
  return opts;
}

} // namespace

int pb_main(int argc, char **argv) {
  pb::app::launch_options opts = parse_args(argc, argv);
  const bool use_software =
      opts.force_software ||
      (!opts.force_gpu && !pb::platform::gpu_can_be_had());
  opts.force_software = use_software;
  const skiff::platform::events::kinds kinds;
  static std::optional<pb::app::program> held;
  pb::app::program &one = held.emplace(opts);
  const skiff::platform::window::options how{
      .title = "Progressive Browser",
      .width = opts.width,
      .height = opts.height,
      .software = use_software,
      .programs = use_software ? std::string{} : pb::platform::programs_dir()};
  return pb_run(one, how, kinds);
}
