// SPDX-License-Identifier: AGPL-3.0-only
// pb.storage: browser profile persistence (prefs.json, bookmarks.json,
// history.json, session.json) with XDG profile directories, 0700/0600
// permissions, and atomic tmp+rename writes in pure C++26.
export module pb.storage;

import std;
import pb.core;

export namespace pb::storage {

namespace fs = std::filesystem;

namespace detail {

struct json_val {
  enum class kind { null_v, bool_v, int_v, str_v, arr_v, obj_v };
  kind type = kind::null_v;
  bool flag = false;
  std::int64_t num = 0;
  std::string str;
  std::vector<json_val> arr;
  std::vector<std::pair<std::string, json_val>> obj;

  [[nodiscard]] const json_val *get(std::string_view key) const noexcept {
    if (type != kind::obj_v)
      return nullptr;
    for (const auto &[k, v] : obj)
      if (k == key)
        return &v;
    return nullptr;
  }

  [[nodiscard]] std::optional<std::string> as_string() const {
    if (type == kind::str_v)
      return str;
    return std::nullopt;
  }

  [[nodiscard]] std::optional<bool> as_bool() const noexcept {
    if (type == kind::bool_v)
      return flag;
    return std::nullopt;
  }

  [[nodiscard]] std::optional<std::int64_t> as_int() const noexcept {
    if (type == kind::int_v)
      return num;
    return std::nullopt;
  }
};

struct json_parser {
  std::string_view src;
  std::size_t pos = 0;

  void skip_ws() noexcept {
    while (pos < src.size()) {
      const char c = src[pos];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        ++pos;
      else
        break;
    }
  }

  [[nodiscard]] bool parse_string(std::string &out) {
    skip_ws();
    if (pos >= src.size() || src[pos] != '"')
      return false;
    ++pos;
    out.clear();
    while (pos < src.size()) {
      const char c = src[pos++];
      if (c == '"')
        return true;
      if (c == '\\') {
        if (pos >= src.size())
          return false;
        const char e = src[pos++];
        switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (pos + 4 > src.size())
            return false;
          unsigned code = 0;
          const auto [p, ec] =
              std::from_chars(src.data() + pos, src.data() + pos + 4, code, 16);
          if (ec != std::errc{})
            return false;
          pos += 4;
          if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (code >> 6)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          } else {
            out.push_back(static_cast<char>(0xE0u | (code >> 12)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          }
          break;
        }
        default:
          return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  [[nodiscard]] bool parse_value(json_val &out, int depth = 0) {
    if (depth > 32)
      return false;
    skip_ws();
    if (pos >= src.size())
      return false;
    const char c = src[pos];
    if (c == '"') {
      out.type = json_val::kind::str_v;
      return parse_string(out.str);
    }
    if (c == '{') {
      ++pos;
      out.type = json_val::kind::obj_v;
      out.obj.clear();
      skip_ws();
      if (pos < src.size() && src[pos] == '}') {
        ++pos;
        return true;
      }
      while (pos < src.size()) {
        std::string key;
        if (!parse_string(key))
          return false;
        skip_ws();
        if (pos >= src.size() || src[pos] != ':')
          return false;
        ++pos;
        json_val val;
        if (!parse_value(val, depth + 1))
          return false;
        out.obj.emplace_back(std::move(key), std::move(val));
        skip_ws();
        if (pos < src.size() && src[pos] == ',') {
          ++pos;
          continue;
        }
        if (pos < src.size() && src[pos] == '}') {
          ++pos;
          return true;
        }
        return false;
      }
      return false;
    }
    if (c == '[') {
      ++pos;
      out.type = json_val::kind::arr_v;
      out.arr.clear();
      skip_ws();
      if (pos < src.size() && src[pos] == ']') {
        ++pos;
        return true;
      }
      while (pos < src.size()) {
        json_val elem;
        if (!parse_value(elem, depth + 1))
          return false;
        out.arr.push_back(std::move(elem));
        skip_ws();
        if (pos < src.size() && src[pos] == ',') {
          ++pos;
          continue;
        }
        if (pos < src.size() && src[pos] == ']') {
          ++pos;
          return true;
        }
        return false;
      }
      return false;
    }
    if (src.substr(pos).starts_with("true")) {
      pos += 4;
      out.type = json_val::kind::bool_v;
      out.flag = true;
      return true;
    }
    if (src.substr(pos).starts_with("false")) {
      pos += 5;
      out.type = json_val::kind::bool_v;
      out.flag = false;
      return true;
    }
    if (src.substr(pos).starts_with("null")) {
      pos += 4;
      out.type = json_val::kind::null_v;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      std::size_t end = pos;
      if (src[end] == '-')
        ++end;
      while (end < src.size() && src[end] >= '0' && src[end] <= '9')
        ++end;
      std::int64_t val = 0;
      const auto [ptr, ec] =
          std::from_chars(src.data() + pos, src.data() + end, val);
      if (ec != std::errc{})
        return false;
      pos = static_cast<std::size_t>(ptr - src.data());
      out.type = json_val::kind::int_v;
      out.num = val;
      return true;
    }
    return false;
  }
};

[[nodiscard]] inline std::string escape_json(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\b': out += "\\b"; break;
    case '\f': out += "\\f"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20u) {
        static constexpr char hex[] = "0123456789abcdef";
        out += "\\u00";
        out.push_back(hex[(c >> 4) & 0xFu]);
        out.push_back(hex[c & 0xFu]);
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
  }
  out.push_back('"');
  return out;
}

[[nodiscard]] inline std::optional<json_val> read_json_file(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return std::nullopt;
  std::string content((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
  json_parser parser{content};
  json_val root;
  if (!parser.parse_value(root))
    return std::nullopt;
  return root;
}

inline bool write_atomic_file(const fs::path &target, std::string_view data) {
  std::error_code ec;
  fs::create_directories(target.parent_path(), ec);
  fs::permissions(target.parent_path(), fs::perms::owner_all,
                  fs::perm_options::replace, ec);
  fs::path tmp = target;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.flush();
    if (!out)
      return false;
  }
  fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
  fs::rename(tmp, target, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

inline void append_tab_json(std::string &out, const tab &t,
                            std::string_view indent) {
  out += indent;
  out += "{ \"title\": " + escape_json(t.title);
  out += ", \"url\": " + escape_json(t.url);
  out += ", \"pinned\": " + std::string(t.pinned ? "true" : "false");
  out += ", \"zoom_percent\": " + std::to_string(t.zoom_percent);
  out += ", \"container\": " + escape_json(container_key(t.container));
  out += " }";
}

} // namespace detail

[[nodiscard]] inline std::string default_profile_dir() {
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0')
    return (fs::path(xdg) / "progressive-browser" / "default").string();
  if (const char *home = std::getenv("HOME"); home && home[0] != '\0')
    return (fs::path(home) / ".config" / "progressive-browser" / "default")
        .string();
  return "/tmp/progressive-browser-profile";
}

inline bool load_profile(const std::string &dir_str, browser_state &state) {
  if (dir_str.empty())
    return false;
  const fs::path dir(dir_str);
  bool loaded_any = false;

  // 1. prefs.json
  if (const auto root = detail::read_json_file(dir / "prefs.json")) {
    loaded_any = true;
    if (const auto *v = root->get("era"); v && v->as_string()) {
      if (const auto parsed = era_of(*v->as_string()))
        state.era = *parsed;
    }
    if (const auto *v = root->get("scheme"); v && v->as_string()) {
      if (const auto parsed = scheme_of(*v->as_string()))
        state.scheme = *parsed;
    }
    if (const auto *v = root->get("density"); v && v->as_string()) {
      if (const auto parsed = density_of(*v->as_string()))
        state.density = *parsed;
    }
    if (const auto *v = root->get("show_bookmarks_bar"); v && v->as_bool())
      state.show_bookmarks_bar = *v->as_bool();
    if (const auto *v = root->get("vertical_tabs"); v && v->as_bool())
      state.vertical_tabs = *v->as_bool();
    if (const auto *v = root->get("sidebar_expanded"); v && v->as_bool())
      state.sidebar_expanded = *v->as_bool();
    if (const auto *v = root->get("restore_session"); v && v->as_bool())
      state.prefs.restore_session = *v->as_bool();
    if (const auto *v = root->get("default_zoom_percent"); v && v->as_int())
      state.prefs.default_zoom_percent =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 50, 200));
    if (const auto *v = root->get("zoom_text_only"); v && v->as_bool())
      state.prefs.zoom_text_only = *v->as_bool();
    if (const auto *v = root->get("open_links_in_tabs"); v && v->as_bool())
      state.prefs.open_links_in_tabs = *v->as_bool();
    if (const auto *v = root->get("switch_to_new_tabs"); v && v->as_bool())
      state.prefs.switch_to_new_tabs = *v->as_bool();
    if (const auto *v = root->get("confirm_close_multiple_tabs");
        v && v->as_bool())
      state.prefs.confirm_close_multiple_tabs = *v->as_bool();
    if (const auto *v = root->get("enable_container_tabs"); v && v->as_bool())
      state.prefs.enable_container_tabs = *v->as_bool();
    if (const auto *v = root->get("downloads_always_ask"); v && v->as_bool())
      state.prefs.downloads_always_ask = *v->as_bool();
    if (const auto *v = root->get("downloads_dir");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.downloads_dir = *v->as_string();
    if (const auto *v = root->get("default_font_family");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.default_font_family = *v->as_string();
    if (const auto *v = root->get("default_font_size"); v && v->as_int())
      state.prefs.default_font_size =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 10, 32));
    if (const auto *v = root->get("font_serif");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.font_serif = *v->as_string();
    if (const auto *v = root->get("font_sans");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.font_sans = *v->as_string();
    if (const auto *v = root->get("font_monospace");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.font_monospace = *v->as_string();
    if (const auto *v = root->get("font_monospace_size"); v && v->as_int())
      state.prefs.font_monospace_size =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 9, 28));
    if (const auto *v = root->get("font_min_size"); v && v->as_int())
      state.prefs.font_min_size =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 24));
    if (const auto *v = root->get("fonts_allow_pages"); v && v->as_bool())
      state.prefs.fonts_allow_pages = *v->as_bool();
    if (const auto *v = root->get("accept_languages");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.accept_languages = *v->as_string();
    if (const auto *v = root->get("spellcheck_enabled"); v && v->as_bool())
      state.prefs.spellcheck_enabled = *v->as_bool();
    if (const auto *v = root->get("use_recommended_performance"); v && v->as_bool())
      state.prefs.use_recommended_performance = *v->as_bool();
    if (const auto *v = root->get("hardware_acceleration"); v && v->as_bool())
      state.prefs.hardware_acceleration = *v->as_bool();
    if (const auto *v = root->get("browsing_autoscroll"); v && v->as_bool())
      state.prefs.browsing_autoscroll = *v->as_bool();
    if (const auto *v = root->get("browsing_smooth_scroll"); v && v->as_bool())
      state.prefs.browsing_smooth_scroll = *v->as_bool();
    if (const auto *v = root->get("caret_browsing"); v && v->as_bool())
      state.prefs.caret_browsing = *v->as_bool();
    if (const auto *v = root->get("find_as_you_type"); v && v->as_bool())
      state.prefs.find_as_you_type = *v->as_bool();
    if (const auto *v = root->get("proxy_mode"); v && v->as_int())
      state.prefs.proxy_mode =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 4));
    if (const auto *v = root->get("proxy_server"); v && v->as_string())
      state.prefs.proxy_server = *v->as_string();
    if (const auto *v = root->get("proxy_http_host"); v && v->as_string())
      state.prefs.proxy_http_host = *v->as_string();
    if (const auto *v = root->get("proxy_http_port"); v && v->as_int())
      state.prefs.proxy_http_port =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 65535));
    if (const auto *v = root->get("proxy_https_sharing"); v && v->as_bool())
      state.prefs.proxy_https_sharing = *v->as_bool();
    if (const auto *v = root->get("proxy_https_host"); v && v->as_string())
      state.prefs.proxy_https_host = *v->as_string();
    if (const auto *v = root->get("proxy_https_port"); v && v->as_int())
      state.prefs.proxy_https_port =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 65535));
    if (const auto *v = root->get("proxy_socks_host"); v && v->as_string())
      state.prefs.proxy_socks_host = *v->as_string();
    if (const auto *v = root->get("proxy_socks_port"); v && v->as_int())
      state.prefs.proxy_socks_port =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 65535));
    if (const auto *v = root->get("proxy_socks_version"); v && v->as_int())
      state.prefs.proxy_socks_version = (*v->as_int() == 4) ? 4 : 5;
    if (const auto *v = root->get("proxy_pac_url"); v && v->as_string())
      state.prefs.proxy_pac_url = *v->as_string();
    if (const auto *v = root->get("proxy_bypass_list"); v && v->as_string())
      state.prefs.proxy_bypass_list = *v->as_string();
    if (const auto *v = root->get("proxy_autologin"); v && v->as_bool())
      state.prefs.proxy_autologin = *v->as_bool();
    if (const auto *v = root->get("proxy_socks_remote_dns"); v && v->as_bool())
      state.prefs.proxy_socks_remote_dns = *v->as_bool();
    if (const auto *v = root->get("doh_mode"); v && v->as_int())
      state.prefs.doh_mode =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 3));
    if (const auto *v = root->get("doh_provider");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.doh_provider = *v->as_string();
    if (const auto *v = root->get("homepage_url");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.homepage_url = *v->as_string();
    if (const auto *v = root->get("newtab_use_home"); v && v->as_bool())
      state.prefs.newtab_use_home = *v->as_bool();
    if (const auto *v = root->get("home_show_search"); v && v->as_bool())
      state.prefs.home_show_search = *v->as_bool();
    if (const auto *v = root->get("home_show_shortcuts"); v && v->as_bool())
      state.prefs.home_show_shortcuts = *v->as_bool();
    if (const auto *v = root->get("home_show_recent"); v && v->as_bool())
      state.prefs.home_show_recent = *v->as_bool();
    if (const auto *v = root->get("search_engine");
        v && v->as_string() && !v->as_string()->empty())
      state.prefs.search_engine = *v->as_string();
    if (const auto *v = root->get("separate_search_bar"); v && v->as_bool())
      state.prefs.separate_search_bar = *v->as_bool();
    if (const auto *v = root->get("provide_search_suggestions");
        v && v->as_bool())
      state.prefs.provide_search_suggestions = *v->as_bool();
    if (const auto *v = root->get("suggest_open_tabs"); v && v->as_bool())
      state.prefs.suggest_open_tabs = *v->as_bool();
    if (const auto *v = root->get("suggest_bookmarks"); v && v->as_bool())
      state.prefs.suggest_bookmarks = *v->as_bool();
    if (const auto *v = root->get("suggest_history"); v && v->as_bool())
      state.prefs.suggest_history = *v->as_bool();
    if (const auto *v = root->get("tracking_protection"); v && v->as_int())
      state.prefs.tracking_protection =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 3));
    if (const auto *v = root->get("block_tracking_content"); v && v->as_bool())
      state.prefs.block_tracking_content = *v->as_bool();
    if (const auto *v = root->get("https_only"); v && v->as_bool())
      state.prefs.https_only = *v->as_bool();
    if (const auto *v = root->get("send_dnt"); v && v->as_bool())
      state.prefs.send_dnt = *v->as_bool();
    if (const auto *v = root->get("send_gpc"); v && v->as_bool())
      state.prefs.send_gpc = *v->as_bool();
    if (const auto *v = root->get("trim_referer"); v && v->as_int())
      state.prefs.trim_referer =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 2));
    if (const auto *v = root->get("block_hyperlink_auditing"); v && v->as_bool())
      state.prefs.block_hyperlink_auditing = *v->as_bool();
    if (const auto *v = root->get("block_third_party_cookies"); v && v->as_bool())
      state.prefs.block_third_party_cookies = *v->as_bool();
    if (const auto *v = root->get("block_popups"); v && v->as_bool())
      state.prefs.block_popups = *v->as_bool();
    if (const auto *v = root->get("javascript_enabled"); v && v->as_bool())
      state.prefs.javascript_enabled = *v->as_bool();
    if (const auto *v = root->get("webrtc_disable_non_proxied_udp");
        v && v->as_bool())
      state.prefs.webrtc_disable_non_proxied_udp = *v->as_bool();
    if (const auto *v = root->get("perm_geolocation"); v && v->as_int())
      state.prefs.perm_geolocation =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 1, 3));
    if (const auto *v = root->get("perm_camera"); v && v->as_int())
      state.prefs.perm_camera =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 1, 3));
    if (const auto *v = root->get("perm_microphone"); v && v->as_int())
      state.prefs.perm_microphone =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 1, 3));
    if (const auto *v = root->get("perm_notifications"); v && v->as_int())
      state.prefs.perm_notifications =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 1, 3));
    if (const auto *v = root->get("perm_autoplay"); v && v->as_int())
      state.prefs.perm_autoplay =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 2));
    if (const auto *v = root->get("perm_clipboard"); v && v->as_int())
      state.prefs.perm_clipboard =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 1, 3));
    if (const auto *v = root->get("history_mode"); v && v->as_int())
      state.prefs.history_mode =
          static_cast<int>(std::clamp<std::int64_t>(*v->as_int(), 0, 2));
    if (const auto *v = root->get("save_history"); v && v->as_bool())
      state.prefs.save_history = *v->as_bool();
    if (const auto *v = root->get("clear_history_on_close"); v && v->as_bool())
      state.prefs.clear_history_on_close = *v->as_bool();
    if (const auto *v = root->get("clear_cookies_on_close"); v && v->as_bool())
      state.prefs.clear_cookies_on_close = *v->as_bool();
    if (const auto *v = root->get("ephemeral_engine_cache"); v && v->as_bool())
      state.prefs.ephemeral_engine_cache = *v->as_bool();
    if (state.vertical_tabs)
      state.sidebar_open = true;
  }

  // 2. bookmarks.json
  if (const auto root = detail::read_json_file(dir / "bookmarks.json");
      root && root->type == detail::json_val::kind::arr_v) {
    loaded_any = true;
    std::vector<bookmark_item> loaded;
    for (const auto &item : root->arr) {
      const auto *t = item.get("title");
      const auto *u = item.get("url");
      if (u && u->as_string() && !u->as_string()->empty()) {
        loaded.push_back(bookmark_item{
            .title = (t && t->as_string() && !t->as_string()->empty())
                         ? *t->as_string()
                         : *u->as_string(),
            .url = *u->as_string(),
        });
      }
    }
    state.bookmarks = std::move(loaded);
  }

  // 3. history.json
  if (state.prefs.save_history) {
    if (const auto root = detail::read_json_file(dir / "history.json");
        root && root->type == detail::json_val::kind::arr_v) {
      loaded_any = true;
      std::vector<history_entry> loaded;
      for (const auto &item : root->arr) {
        const auto *t = item.get("title");
        const auto *u = item.get("url");
        if (u && u->as_string() && !u->as_string()->empty()) {
          loaded.push_back(history_entry{
              .title = (t && t->as_string()) ? *t->as_string() : *u->as_string(),
              .url = *u->as_string(),
          });
        }
      }
      state.history_log = std::move(loaded);
    }
  }

  // 4. session.json (only restored when restore_session is enabled)
  if (!state.prefs.restore_session) {
    const std::string home = state.prefs.homepage_url.empty()
                                 ? "about:newtab"
                                 : state.prefs.homepage_url;
    state.tabs.clear();
    state.tabs.push_back(tab{
        .id = {1},
        .title = is_internal_page(home) ? std::string(internal_page_title(home))
                                        : home,
        .url = home,
        .history = {home},
        .history_index = 0,
        .secure = home.starts_with("https://") || home.starts_with("about:"),
        .zoom_percent = state.prefs.default_zoom_percent,
    });
    state.active_tab = {1};
    state.next_tab_id = 2;
    state.status_text = is_internal_page(home) ? std::string{} : home;
  } else {
    if (const auto root = detail::read_json_file(dir / "session.json");
        root && root->type == detail::json_val::kind::obj_v) {
      if (const auto *tabs_arr = root->get("tabs");
          tabs_arr && tabs_arr->type == detail::json_val::kind::arr_v &&
          !tabs_arr->arr.empty()) {
        loaded_any = true;
        std::vector<tab> restored;
        std::uint64_t next_id = 1;
        for (const auto &item : tabs_arr->arr) {
          const auto *u = item.get("url");
          if (!u || !u->as_string() || u->as_string()->empty())
            continue;
          const std::string url = *u->as_string();
          const auto *t = item.get("title");
          const auto *pin = item.get("pinned");
          const auto *zoom = item.get("zoom_percent");
          const auto *cont = item.get("container");
          bool is_bm = false;
          for (const auto &bm : state.bookmarks)
            if (bm.url == url)
              is_bm = true;
          restored.push_back(tab{
              .id = {next_id++},
              .title = (t && t->as_string() && !t->as_string()->empty())
                           ? *t->as_string()
                           : url,
              .url = url,
              .history = {url},
              .history_index = 0,
              .pinned = pin && pin->as_bool() ? *pin->as_bool() : false,
              .secure = url.starts_with("https://") || url.starts_with("about:"),
              .bookmarked = is_bm,
              .zoom_percent =
                  zoom && zoom->as_int()
                      ? static_cast<int>(std::clamp<std::int64_t>(*zoom->as_int(),
                                                                  30, 300))
                      : 100,
              .container = cont && cont->as_string()
                               ? container_of(*cont->as_string())
                               : tab_container::none,
          });
        }
        if (!restored.empty()) {
          state.tabs = std::move(restored);
          state.next_tab_id = next_id;
          std::size_t active_idx = 0;
          if (const auto *ai = root->get("active_index"); ai && ai->as_int()) {
            const auto raw = *ai->as_int();
            if (raw >= 0 && static_cast<std::size_t>(raw) < state.tabs.size())
              active_idx = static_cast<std::size_t>(raw);
          }
          state.active_tab = state.tabs[active_idx].id;
          state.status_text = state.tabs[active_idx].url;
        }
      }
      if (const auto *closed_arr = root->get("recently_closed");
          closed_arr && closed_arr->type == detail::json_val::kind::arr_v) {
        state.recently_closed.clear();
        for (const auto &item : closed_arr->arr) {
          const auto *u = item.get("url");
          const auto *t = item.get("title");
          const auto *cont = item.get("container");
          if (u && u->as_string() && !u->as_string()->empty()) {
            state.recently_closed.push_back(tab{
                .title = (t && t->as_string()) ? *t->as_string() : *u->as_string(),
                .url = *u->as_string(),
                .history = {*u->as_string()},
                .container = cont && cont->as_string()
                                 ? container_of(*cont->as_string())
                                 : tab_container::none,
            });
          }
        }
      }
    }
  }

  return loaded_any;
}

inline bool save_profile(const std::string &dir_str,
                         const browser_state &state) {
  if (dir_str.empty() || state.ephemeral_mode)
    return false;
  const fs::path dir(dir_str);

  // 1. prefs.json
  const auto bstr = [](bool b) -> std::string { return b ? "true" : "false"; };
  std::string prefs_json = "{\n";
  prefs_json += "  \"era\": " + detail::escape_json(era_key(state.era)) + ",\n";
  prefs_json += "  \"scheme\": " + detail::escape_json(scheme_key(state.scheme)) + ",\n";
  prefs_json += "  \"density\": " + detail::escape_json(density_key(state.density)) + ",\n";
  prefs_json += "  \"show_bookmarks_bar\": " + bstr(state.show_bookmarks_bar) + ",\n";
  prefs_json += "  \"vertical_tabs\": " + bstr(state.vertical_tabs) + ",\n";
  prefs_json += "  \"sidebar_expanded\": " + bstr(state.sidebar_expanded) + ",\n";
  prefs_json += "  \"restore_session\": " + bstr(state.prefs.restore_session) + ",\n";
  prefs_json += "  \"default_zoom_percent\": " + std::to_string(state.prefs.default_zoom_percent) + ",\n";
  prefs_json += "  \"zoom_text_only\": " + bstr(state.prefs.zoom_text_only) + ",\n";
  prefs_json += "  \"open_links_in_tabs\": " + bstr(state.prefs.open_links_in_tabs) + ",\n";
  prefs_json += "  \"switch_to_new_tabs\": " + bstr(state.prefs.switch_to_new_tabs) + ",\n";
  prefs_json += "  \"confirm_close_multiple_tabs\": " + bstr(state.prefs.confirm_close_multiple_tabs) + ",\n";
  prefs_json += "  \"enable_container_tabs\": " + bstr(state.prefs.enable_container_tabs) + ",\n";
  prefs_json += "  \"downloads_always_ask\": " + bstr(state.prefs.downloads_always_ask) + ",\n";
  prefs_json += "  \"downloads_dir\": " + detail::escape_json(state.prefs.downloads_dir) + ",\n";
  prefs_json += "  \"default_font_family\": " + detail::escape_json(state.prefs.default_font_family) + ",\n";
  prefs_json += "  \"default_font_size\": " + std::to_string(state.prefs.default_font_size) + ",\n";
  prefs_json += "  \"font_serif\": " + detail::escape_json(state.prefs.font_serif) + ",\n";
  prefs_json += "  \"font_sans\": " + detail::escape_json(state.prefs.font_sans) + ",\n";
  prefs_json += "  \"font_monospace\": " + detail::escape_json(state.prefs.font_monospace) + ",\n";
  prefs_json += "  \"font_monospace_size\": " + std::to_string(state.prefs.font_monospace_size) + ",\n";
  prefs_json += "  \"font_min_size\": " + std::to_string(state.prefs.font_min_size) + ",\n";
  prefs_json += "  \"fonts_allow_pages\": " + bstr(state.prefs.fonts_allow_pages) + ",\n";
  prefs_json += "  \"accept_languages\": " + detail::escape_json(state.prefs.accept_languages) + ",\n";
  prefs_json += "  \"spellcheck_enabled\": " + bstr(state.prefs.spellcheck_enabled) + ",\n";
  prefs_json += "  \"use_recommended_performance\": " + bstr(state.prefs.use_recommended_performance) + ",\n";
  prefs_json += "  \"hardware_acceleration\": " + bstr(state.prefs.hardware_acceleration) + ",\n";
  prefs_json += "  \"browsing_autoscroll\": " + bstr(state.prefs.browsing_autoscroll) + ",\n";
  prefs_json += "  \"browsing_smooth_scroll\": " + bstr(state.prefs.browsing_smooth_scroll) + ",\n";
  prefs_json += "  \"caret_browsing\": " + bstr(state.prefs.caret_browsing) + ",\n";
  prefs_json += "  \"find_as_you_type\": " + bstr(state.prefs.find_as_you_type) + ",\n";
  prefs_json += "  \"proxy_mode\": " + std::to_string(state.prefs.proxy_mode) + ",\n";
  prefs_json += "  \"proxy_server\": " + detail::escape_json(state.prefs.proxy_server) + ",\n";
  prefs_json += "  \"proxy_http_host\": " + detail::escape_json(state.prefs.proxy_http_host) + ",\n";
  prefs_json += "  \"proxy_http_port\": " + std::to_string(state.prefs.proxy_http_port) + ",\n";
  prefs_json += "  \"proxy_https_sharing\": " + bstr(state.prefs.proxy_https_sharing) + ",\n";
  prefs_json += "  \"proxy_https_host\": " + detail::escape_json(state.prefs.proxy_https_host) + ",\n";
  prefs_json += "  \"proxy_https_port\": " + std::to_string(state.prefs.proxy_https_port) + ",\n";
  prefs_json += "  \"proxy_socks_host\": " + detail::escape_json(state.prefs.proxy_socks_host) + ",\n";
  prefs_json += "  \"proxy_socks_port\": " + std::to_string(state.prefs.proxy_socks_port) + ",\n";
  prefs_json += "  \"proxy_socks_version\": " + std::to_string(state.prefs.proxy_socks_version) + ",\n";
  prefs_json += "  \"proxy_pac_url\": " + detail::escape_json(state.prefs.proxy_pac_url) + ",\n";
  prefs_json += "  \"proxy_bypass_list\": " + detail::escape_json(state.prefs.proxy_bypass_list) + ",\n";
  prefs_json += "  \"proxy_autologin\": " + bstr(state.prefs.proxy_autologin) + ",\n";
  prefs_json += "  \"proxy_socks_remote_dns\": " + bstr(state.prefs.proxy_socks_remote_dns) + ",\n";
  prefs_json += "  \"doh_mode\": " + std::to_string(state.prefs.doh_mode) + ",\n";
  prefs_json += "  \"doh_provider\": " + detail::escape_json(state.prefs.doh_provider) + ",\n";
  prefs_json += "  \"homepage_url\": " + detail::escape_json(state.prefs.homepage_url) + ",\n";
  prefs_json += "  \"newtab_use_home\": " + bstr(state.prefs.newtab_use_home) + ",\n";
  prefs_json += "  \"home_show_search\": " + bstr(state.prefs.home_show_search) + ",\n";
  prefs_json += "  \"home_show_shortcuts\": " + bstr(state.prefs.home_show_shortcuts) + ",\n";
  prefs_json += "  \"home_show_recent\": " + bstr(state.prefs.home_show_recent) + ",\n";
  prefs_json += "  \"search_engine\": " + detail::escape_json(state.prefs.search_engine) + ",\n";
  prefs_json += "  \"separate_search_bar\": " + bstr(state.prefs.separate_search_bar) + ",\n";
  prefs_json += "  \"provide_search_suggestions\": " + bstr(state.prefs.provide_search_suggestions) + ",\n";
  prefs_json += "  \"suggest_open_tabs\": " + bstr(state.prefs.suggest_open_tabs) + ",\n";
  prefs_json += "  \"suggest_bookmarks\": " + bstr(state.prefs.suggest_bookmarks) + ",\n";
  prefs_json += "  \"suggest_history\": " + bstr(state.prefs.suggest_history) + ",\n";
  prefs_json += "  \"tracking_protection\": " + std::to_string(state.prefs.tracking_protection) + ",\n";
  prefs_json += "  \"block_tracking_content\": " + bstr(state.prefs.block_tracking_content) + ",\n";
  prefs_json += "  \"https_only\": " + bstr(state.prefs.https_only) + ",\n";
  prefs_json += "  \"send_dnt\": " + bstr(state.prefs.send_dnt) + ",\n";
  prefs_json += "  \"send_gpc\": " + bstr(state.prefs.send_gpc) + ",\n";
  prefs_json += "  \"trim_referer\": " + std::to_string(state.prefs.trim_referer) + ",\n";
  prefs_json += "  \"block_hyperlink_auditing\": " + bstr(state.prefs.block_hyperlink_auditing) + ",\n";
  prefs_json += "  \"block_third_party_cookies\": " + bstr(state.prefs.block_third_party_cookies) + ",\n";
  prefs_json += "  \"block_popups\": " + bstr(state.prefs.block_popups) + ",\n";
  prefs_json += "  \"javascript_enabled\": " + bstr(state.prefs.javascript_enabled) + ",\n";
  prefs_json += "  \"webrtc_disable_non_proxied_udp\": " + bstr(state.prefs.webrtc_disable_non_proxied_udp) + ",\n";
  prefs_json += "  \"perm_geolocation\": " + std::to_string(state.prefs.perm_geolocation) + ",\n";
  prefs_json += "  \"perm_camera\": " + std::to_string(state.prefs.perm_camera) + ",\n";
  prefs_json += "  \"perm_microphone\": " + std::to_string(state.prefs.perm_microphone) + ",\n";
  prefs_json += "  \"perm_notifications\": " + std::to_string(state.prefs.perm_notifications) + ",\n";
  prefs_json += "  \"perm_autoplay\": " + std::to_string(state.prefs.perm_autoplay) + ",\n";
  prefs_json += "  \"perm_clipboard\": " + std::to_string(state.prefs.perm_clipboard) + ",\n";
  prefs_json += "  \"history_mode\": " + std::to_string(state.prefs.history_mode) + ",\n";
  prefs_json += "  \"save_history\": " + bstr(state.prefs.save_history) + ",\n";
  prefs_json += "  \"clear_history_on_close\": " + bstr(state.prefs.clear_history_on_close) + ",\n";
  prefs_json += "  \"clear_cookies_on_close\": " + bstr(state.prefs.clear_cookies_on_close) + ",\n";
  prefs_json += "  \"ephemeral_engine_cache\": " + bstr(state.prefs.ephemeral_engine_cache) + "\n";
  prefs_json += "}\n";
  if (!detail::write_atomic_file(dir / "prefs.json", prefs_json))
    return false;

  // 2. bookmarks.json
  std::string bm_json = "[\n";
  for (std::size_t i = 0; i < state.bookmarks.size(); ++i) {
    bm_json += "  { \"title\": " + detail::escape_json(state.bookmarks[i].title);
    bm_json += ", \"url\": " + detail::escape_json(state.bookmarks[i].url) + " }";
    if (i + 1 < state.bookmarks.size())
      bm_json.push_back(',');
    bm_json.push_back('\n');
  }
  bm_json += "]\n";
  if (!detail::write_atomic_file(dir / "bookmarks.json", bm_json))
    return false;

  // 3. history.json
  std::string hist_json = "[\n";
  if (state.prefs.save_history) {
    for (std::size_t i = 0; i < state.history_log.size(); ++i) {
      hist_json += "  { \"title\": " + detail::escape_json(state.history_log[i].title);
      hist_json += ", \"url\": " + detail::escape_json(state.history_log[i].url) + " }";
      if (i + 1 < state.history_log.size())
        hist_json.push_back(',');
      hist_json.push_back('\n');
    }
  }
  hist_json += "]\n";
  if (!detail::write_atomic_file(dir / "history.json", hist_json))
    return false;

  // 4. session.json
  std::size_t active_idx = 0;
  for (std::size_t i = 0; i < state.tabs.size(); ++i) {
    if (state.tabs[i].id == state.active_tab) {
      active_idx = i;
      break;
    }
  }
  std::string sess_json = "{\n";
  sess_json += "  \"active_index\": " + std::to_string(active_idx) + ",\n";
  sess_json += "  \"tabs\": [\n";
  for (std::size_t i = 0; i < state.tabs.size(); ++i) {
    detail::append_tab_json(sess_json, state.tabs[i], "    ");
    if (i + 1 < state.tabs.size())
      sess_json.push_back(',');
    sess_json.push_back('\n');
  }
  sess_json += "  ],\n";
  sess_json += "  \"recently_closed\": [\n";
  for (std::size_t i = 0; i < state.recently_closed.size(); ++i) {
    detail::append_tab_json(sess_json, state.recently_closed[i], "    ");
    if (i + 1 < state.recently_closed.size())
      sess_json.push_back(',');
    sess_json.push_back('\n');
  }
  sess_json += "  ]\n";
  sess_json += "}\n";
  return detail::write_atomic_file(dir / "session.json", sess_json);
}

} // namespace pb::storage
