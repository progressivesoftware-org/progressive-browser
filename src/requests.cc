// SPDX-License-Identifier: AGPL-3.0-only
// pb.requests: typed UI actions queued by controls and drained between frames.
export module pb.requests;

import std;
import splice;
import pb.core;

export namespace pb {

struct select_tab {
  tab_id id{};
};
struct new_tab {
  std::string url;
};
struct close_tab {
  tab_id id{};
};
struct go_back {};
struct go_forward {};
struct reload_tab {};
struct navigate {
  std::string input;
};
struct toggle_bookmark {};
struct toggle_bookmarks_bar {};
struct toggle_sidebar {};
struct toggle_app_menu {};
struct close_popups {};
struct set_era {
  ui_era era = ui_era::proton;
};
struct toggle_scheme {};

using request = spl::variant<
    select_tab,
    new_tab,
    close_tab,
    go_back,
    go_forward,
    reload_tab,
    navigate,
    toggle_bookmark,
    toggle_bookmarks_bar,
    toggle_sidebar,
    toggle_app_menu,
    close_popups,
    set_era,
    toggle_scheme>;

class requests {
public:
  void ask(request one) { fQueue.push_back(std::move(one)); }

  [[nodiscard]] std::vector<request> drain() {
    std::vector<request> out;
    out.swap(fQueue);
    return out;
  }

  [[nodiscard]] bool empty() const noexcept { return fQueue.empty(); }

private:
  std::vector<request> fQueue;
};

} // namespace pb
