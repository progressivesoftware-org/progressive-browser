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
struct search_submit {
  std::string query;
};
struct toggle_bookmark {};
struct toggle_bookmarks_bar {};
struct toggle_sidebar {};
struct toggle_app_menu {};
struct toggle_find {};
struct close_find {};
struct find_query_submit {
  std::string query;
};
struct find_step {
  bool forward = true;
};
struct toggle_find_opt {
  find_option opt = find_option::highlight_all;
};
struct close_popups {};
struct set_era {
  ui_era era = ui_era::proton;
};
struct toggle_scheme {};
struct zoom_change {
  int delta = 0; // 0 resets to 100%
};

using request = spl::variant<
    select_tab,
    new_tab,
    close_tab,
    go_back,
    go_forward,
    reload_tab,
    navigate,
    search_submit,
    toggle_bookmark,
    toggle_bookmarks_bar,
    toggle_sidebar,
    toggle_app_menu,
    toggle_find,
    close_find,
    find_query_submit,
    find_step,
    toggle_find_opt,
    close_popups,
    set_era,
    toggle_scheme,
    zoom_change>;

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
