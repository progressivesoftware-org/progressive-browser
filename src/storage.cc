// SPDX-License-Identifier: AGPL-3.0-only
// pb.storage: browser profile persistence (prefs.json, bookmarks.json,
// history.json, session.json) with XDG profile directories, 0700/0600
// permissions, and atomic tmp+rename writes in pure C++26.
module;
#if defined(__linux__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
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
  static std::atomic<std::uint64_t> tmp_seq{0};
  const std::uint64_t seq = tmp_seq.fetch_add(1, std::memory_order_relaxed);
#if defined(__linux__)
  const std::string suffix =
      ".tmp." + std::to_string(static_cast<long>(::getpid())) + "." +
      std::to_string(seq);
#else
  const std::string suffix = ".tmp." + std::to_string(seq);
#endif
  fs::path tmp = target;
  tmp += suffix;
#if defined(__linux__)
  // Create temp file atomically with strict 0600 permissions before writing
  // any bytes (eliminates umask/TOCTOU window for vault.pbenc / .pb-engine-key).
  const int fd =
      ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_TRUNC | O_CLOEXEC,
             0600);
  if (fd < 0)
    return false;
  std::size_t written = 0;
  while (written < data.size()) {
    const ssize_t n =
        ::write(fd, data.data() + written, data.size() - written);
    if (n <= 0) {
      ::close(fd);
      fs::remove(tmp, ec);
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  (void)::fsync(fd);
  if (::close(fd) != 0) {
    fs::remove(tmp, ec);
    return false;
  }
#else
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
#endif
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
  // Persist bounded back/forward history (up to last 16 entries) so restored
  // Firefox sessions keep full Back/Forward navigation fidelity.
  if (t.history.size() > 1) {
    const std::size_t max_h = 16;
    const std::size_t start = t.history.size() > max_h ? t.history.size() - max_h : 0;
    const std::size_t rel_idx =
        t.history_index >= start ? (t.history_index - start) : 0;
    out += ", \"history_index\": " + std::to_string(rel_idx);
    out += ", \"history\": [";
    for (std::size_t i = start; i < t.history.size(); ++i) {
      if (i > start)
        out += ", ";
      out += escape_json(t.history[i]);
    }
    out += "]";
  }
  out += " }";
}

} // namespace detail

[[nodiscard]] inline std::string default_profile_dir() {
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0')
    return (fs::path(xdg) / "progressive-browser" / "default").string();
  if (const char *home = std::getenv("HOME"); home && home[0] != '\0')
    return (fs::path(home) / ".config" / "progressive-browser" / "default")
        .string();
  if (const char *rt = std::getenv("XDG_RUNTIME_DIR"); rt && rt[0] != '\0')
    return (fs::path(rt) / "progressive-browser" / "default").string();
#if defined(__linux__)
  return "/tmp/progressive-browser-profile-" +
         std::to_string(static_cast<unsigned long>(::getuid()));
#else
  return "/tmp/progressive-browser-profile";
#endif
}

// Block 4 (#16/#17): Best-effort forensic zero-overwrite before unlinking
// deleted profile files (history.json, session.json, SQLite -wal/-shm,
// LevelDB .log/.ldb/.sst, GPUCache, HTTP Cache).
inline void secure_wipe_file(const fs::path &target) {
  std::error_code ec;
  if (!fs::is_regular_file(target, ec) || ec)
    return;
  const auto sz = fs::file_size(target, ec);
  if (!ec && sz > 0) {
    std::fstream f(target, std::ios::in | std::ios::out | std::ios::binary);
    if (f) {
      std::array<char, 65536> zeros{};
      std::uintmax_t left = sz;
      while (left > 0 && f) {
        const auto chunk = static_cast<std::streamsize>(
            std::min<std::uintmax_t>(left, zeros.size()));
        f.write(zeros.data(), chunk);
        left -= static_cast<std::uintmax_t>(chunk);
      }
      f.flush();
    }
  }
  fs::remove(target, ec);
}

inline void secure_wipe_tree(const fs::path &dir) {
  std::error_code ec;
  if (!fs::exists(dir, ec) || ec)
    return;
  if (fs::is_regular_file(dir, ec)) {
    secure_wipe_file(dir);
    return;
  }
  std::vector<fs::path> files;
  for (fs::recursive_directory_iterator it(
           dir, fs::directory_options::skip_permission_denied, ec),
       end;
       it != end && !ec; it.increment(ec)) {
    std::error_code fe;
    if (it->is_regular_file(fe) && !fe)
      files.push_back(it->path());
  }
  for (const auto &p : files)
    secure_wipe_file(p);
  fs::remove_all(dir, ec);
}

namespace vault {
[[nodiscard]] inline std::optional<std::string>
encrypt_profile_json(std::string_view plain_json,
                     std::string_view profile_key_hex,
                     std::string_view aad_label);
[[nodiscard]] inline std::optional<detail::json_val>
decrypt_profile_json(const detail::json_val &root,
                     std::string_view profile_key_hex,
                     std::string_view aad_label);
} // namespace vault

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
    if (const auto *v = root->get("primary_password_enabled"); v && v->as_bool())
      state.prefs.primary_password_enabled = *v->as_bool();
    if (const auto *v = root->get("isolate_nss_certdb"); v && v->as_bool())
      state.prefs.isolate_nss_certdb = *v->as_bool();
    if (const auto *v = root->get("fp_resist_fingerprinting"); v && v->as_bool())
      state.prefs.fp_resist_fingerprinting = *v->as_bool();
    if (const auto *v = root->get("fp_canvas_noise"); v && v->as_bool())
      state.prefs.fp_canvas_noise = *v->as_bool();
    if (const auto *v = root->get("fp_webgl_mask"); v && v->as_bool())
      state.prefs.fp_webgl_mask = *v->as_bool();
    if (const auto *v = root->get("fp_audio_noise"); v && v->as_bool())
      state.prefs.fp_audio_noise = *v->as_bool();
    if (const auto *v = root->get("fp_cap_hardware"); v && v->as_bool())
      state.prefs.fp_cap_hardware = *v->as_bool();
    if (const auto *v = root->get("fp_spoof_timezone_utc"); v && v->as_bool())
      state.prefs.fp_spoof_timezone_utc = *v->as_bool();
    if (const auto *v = root->get("fp_letterboxing"); v && v->as_bool())
      state.prefs.fp_letterboxing = *v->as_bool();
    if (const auto *v = root->get("image_block_all"); v && v->as_bool())
      state.prefs.image_block_all = *v->as_bool();
    if (const auto *v = root->get("image_block_webp"); v && v->as_bool())
      state.prefs.image_block_webp = *v->as_bool();
    if (const auto *v = root->get("image_block_avif"); v && v->as_bool())
      state.prefs.image_block_avif = *v->as_bool();
    if (const auto *v = root->get("image_block_gif"); v && v->as_bool())
      state.prefs.image_block_gif = *v->as_bool();
    if (const auto *v = root->get("image_block_svg"); v && v->as_bool())
      state.prefs.image_block_svg = *v->as_bool();
    if (const auto *v = root->get("image_block_png"); v && v->as_bool())
      state.prefs.image_block_png = *v->as_bool();
    if (const auto *v = root->get("image_block_jpeg"); v && v->as_bool())
      state.prefs.image_block_jpeg = *v->as_bool();
    if (const auto *v = root->get("image_block_bmp_ico"); v && v->as_bool())
      state.prefs.image_block_bmp_ico = *v->as_bool();
    if (const auto *v = root->get("image_filter_strip_accept");
        v && v->as_bool())
      state.prefs.image_filter_strip_accept = *v->as_bool();
    if (const auto *v = root->get("image_blocked_extensions");
        v && v->as_string())
      state.prefs.image_blocked_extensions = *v->as_string();
    if (const auto *v = root->get("block_local_network_access");
        v && v->as_bool())
      state.prefs.block_local_network_access = *v->as_bool();
    if (const auto *v = root->get("block_speculation_prefetch");
        v && v->as_bool())
      state.prefs.block_speculation_prefetch = *v->as_bool();
    if (const auto *v = root->get("harden_tls_hsts_altsvc");
        v && v->as_bool())
      state.prefs.harden_tls_hsts_altsvc = *v->as_bool();
    if (const auto *v = root->get("proxy_fail_closed"); v && v->as_bool())
      state.prefs.proxy_fail_closed = *v->as_bool();
    if (const auto *v = root->get("strip_tracking_params"); v && v->as_bool())
      state.prefs.strip_tracking_params = *v->as_bool();
    if (const auto *v = root->get("block_bounce_tracking"); v && v->as_bool())
      state.prefs.block_bounce_tracking = *v->as_bool();
    if (const auto *v = root->get("container_proxy_personal");
        v && v->as_string())
      state.prefs.container_proxy_personal = *v->as_string();
    if (const auto *v = root->get("container_proxy_work");
        v && v->as_string())
      state.prefs.container_proxy_work = *v->as_string();
    if (const auto *v = root->get("container_proxy_banking");
        v && v->as_string())
      state.prefs.container_proxy_banking = *v->as_string();
    if (const auto *v = root->get("container_proxy_shopping");
        v && v->as_string())
      state.prefs.container_proxy_shopping = *v->as_string();
    if (const auto *v = root->get("sqlite_secure_delete"); v && v->as_bool())
      state.prefs.sqlite_secure_delete = *v->as_bool();
    if (const auto *v = root->get("block_service_workers"); v && v->as_bool())
      state.prefs.block_service_workers = *v->as_bool();
    if (const auto *v = root->get("jit_default_disabled"); v && v->as_bool())
      state.prefs.jit_default_disabled = *v->as_bool();
    if (const auto *v = root->get("webgl_default_disabled"); v && v->as_bool())
      state.prefs.webgl_default_disabled = *v->as_bool();
    if (const auto *v = root->get("jit_allowlist"); v && v->as_string())
      state.prefs.jit_allowlist = *v->as_string();
    if (const auto *v = root->get("webgl_allowlist"); v && v->as_string())
      state.prefs.webgl_allowlist = *v->as_string();
    if (const auto *v = root->get("matrix_firewall_enabled"); v && v->as_bool())
      state.prefs.matrix_firewall_enabled = *v->as_bool();
    if (const auto *v = root->get("matrix_block_mask"); v && v->as_int())
      state.prefs.matrix_block_mask =
          static_cast<std::uint32_t>(std::max<std::int64_t>(0, *v->as_int()));
    if (const auto *v = root->get("matrix_allowlist"); v && v->as_string())
      state.prefs.matrix_allowlist = *v->as_string();
    if (const auto *v = root->get("freeze_background_tabs"); v && v->as_bool())
      state.prefs.freeze_background_tabs = *v->as_bool();
    if (const auto *v = root->get("block_compression_dict"); v && v->as_bool())
      state.prefs.block_compression_dict = *v->as_bool();
    if (const auto *v = root->get("strip_auth_on_redirect"); v && v->as_bool())
      state.prefs.strip_auth_on_redirect = *v->as_bool();
    if (const auto *v = root->get("block_csp_reports"); v && v->as_bool())
      state.prefs.block_csp_reports = *v->as_bool();
    if (const auto *v = root->get("block_origin_trials"); v && v->as_bool())
      state.prefs.block_origin_trials = *v->as_bool();
    if (const auto *v = root->get("block_external_protocols"); v && v->as_bool())
      state.prefs.block_external_protocols = *v->as_bool();
    if (const auto *v = root->get("block_mixed_content"); v && v->as_bool())
      state.prefs.block_mixed_content = *v->as_bool();
    if (const auto *v = root->get("offline_mode"); v && v->as_bool())
      state.prefs.offline_mode = *v->as_bool();
    if (const auto *v = root->get("container_auto_purge"); v && v->as_bool())
      state.prefs.container_auto_purge = *v->as_bool();
    if (const auto *v = root->get("force_nosniff"); v && v->as_bool())
      state.prefs.force_nosniff = *v->as_bool();
    if (const auto *v = root->get("webrtc_hard_disable"); v && v->as_bool())
      state.prefs.webrtc_hard_disable = *v->as_bool();
    if (const auto *v = root->get("disable_ipv6"); v && v->as_bool())
      state.prefs.disable_ipv6 = *v->as_bool();
    if (const auto *v = root->get("block_dns_rebinding"); v && v->as_bool())
      state.prefs.block_dns_rebinding = *v->as_bool();
    if (const auto *v = root->get("block_storage_access_api"); v && v->as_bool())
      state.prefs.block_storage_access_api = *v->as_bool();
    if (const auto *v = root->get("block_clipboard_read"); v && v->as_bool())
      state.prefs.block_clipboard_read = *v->as_bool();
    if (const auto *v = root->get("strip_3p_etag"); v && v->as_bool())
      state.prefs.strip_3p_etag = *v->as_bool();
    if (const auto *v = root->get("enforce_coop_same_origin"); v && v->as_bool())
      state.prefs.enforce_coop_same_origin = *v->as_bool();
    if (const auto *v = root->get("block_url_credentials"); v && v->as_bool())
      state.prefs.block_url_credentials = *v->as_bool();
    if (const auto *v = root->get("tls_min_1_3"); v && v->as_bool())
      state.prefs.tls_min_1_3 = *v->as_bool();
    if (const auto *v = root->get("cookie_max_days"); v && v->as_int())
      state.prefs.cookie_max_days =
          std::clamp(static_cast<int>(*v->as_int()), 0, 400);
    if (const auto *v = root->get("disable_shared_array_buffer"); v && v->as_bool())
      state.prefs.disable_shared_array_buffer = *v->as_bool();
    if (const auto *v = root->get("disable_wasm_simd_gc"); v && v->as_bool())
      state.prefs.disable_wasm_simd_gc = *v->as_bool();
    if (const auto *v = root->get("disable_media_preload"); v && v->as_bool())
      state.prefs.disable_media_preload = *v->as_bool();
    if (const auto *v = root->get("block_mixed_forms"); v && v->as_bool())
      state.prefs.block_mixed_forms = *v->as_bool();
    if (const auto *v = root->get("mask_os_window_title"); v && v->as_bool())
      state.prefs.mask_os_window_title = *v->as_bool();
    if (const auto *v = root->get("v8_max_heap_mb"); v && v->as_int())
      state.prefs.v8_max_heap_mb =
          std::clamp(static_cast<int>(*v->as_int()), 0, 8192);
    if (const auto *v = root->get("disallow_cross_site_referrer_relax");
        v && v->as_bool())
      state.prefs.disallow_cross_site_referrer_relax = *v->as_bool();
    if (const auto *v = root->get("disable_disk_code_cache"); v && v->as_bool())
      state.prefs.disable_disk_code_cache = *v->as_bool();
    if (const auto *v = root->get("storage_quota_cap_mb"); v && v->as_int())
      state.prefs.storage_quota_cap_mb =
          std::clamp(static_cast<int>(*v->as_int()), 0, 16384);
    if (const auto *v = root->get("disable_media_capture_stream");
        v && v->as_bool())
      state.prefs.disable_media_capture_stream = *v->as_bool();
    if (const auto *v = root->get("disable_pointer_lock"); v && v->as_bool())
      state.prefs.disable_pointer_lock = *v->as_bool();
    if (const auto *v = root->get("block_back_hijack_beforeunload");
        v && v->as_bool())
      state.prefs.block_back_hijack_beforeunload = *v->as_bool();
    if (const auto *v = root->get("force_allow_paste"); v && v->as_bool())
      state.prefs.force_allow_paste = *v->as_bool();
    if (const auto *v = root->get("force_context_menu"); v && v->as_bool())
      state.prefs.force_context_menu = *v->as_bool();
    if (const auto *v = root->get("remote_fonts_mode"); v && v->as_int())
      state.prefs.remote_fonts_mode =
          std::clamp(static_cast<int>(*v->as_int()), 0, 2);
    if (const auto *v = root->get("inject_upgrade_insecure_requests");
        v && v->as_bool())
      state.prefs.inject_upgrade_insecure_requests = *v->as_bool();
    if (const auto *v = root->get("inject_baseline_csp"); v && v->as_bool())
      state.prefs.inject_baseline_csp = *v->as_bool();
    if (const auto *v = root->get("strip_http_link_preload"); v && v->as_bool())
      state.prefs.strip_http_link_preload = *v->as_bool();
    if (const auto *v = root->get("disable_ws_deflate"); v && v->as_bool())
      state.prefs.disable_ws_deflate = *v->as_bool();
    if (const auto *v = root->get("strip_pac_url_path"); v && v->as_bool())
      state.prefs.strip_pac_url_path = *v->as_bool();
    if (const auto *v = root->get("spoof_navigator_online"); v && v->as_bool())
      state.prefs.spoof_navigator_online = *v->as_bool();
    if (const auto *v = root->get("disable_eme"); v && v->as_bool())
      state.prefs.disable_eme = *v->as_bool();
    if (const auto *v = root->get("disable_cookie_store"); v && v->as_bool())
      state.prefs.disable_cookie_store = *v->as_bool();
    if (const auto *v = root->get("disable_cross_tab_sync"); v && v->as_bool())
      state.prefs.disable_cross_tab_sync = *v->as_bool();
    if (const auto *v = root->get("disable_fullscreen_api"); v && v->as_bool())
      state.prefs.disable_fullscreen_api = *v->as_bool();
    if (const auto *v = root->get("disable_video_pip"); v && v->as_bool())
      state.prefs.disable_video_pip = *v->as_bool();
    if (const auto *v = root->get("android_bottom_toolbar"); v && v->as_bool())
      state.prefs.android_bottom_toolbar = *v->as_bool();
    if (const auto *v = root->get("librejs_mode"); v && v->as_int())
      state.prefs.librejs_mode =
          std::clamp(static_cast<int>(*v->as_int()), 0, 2);
    if (const auto *v = root->get("reader_mode"); v && v->as_bool())
      state.prefs.reader_mode = *v->as_bool();
    if (const auto *v = root->get("security_preset"); v && v->as_int())
      state.prefs.security_preset =
          std::clamp(static_cast<int>(*v->as_int()), 0, 3);
    if (state.vertical_tabs)
      state.sidebar_open = true;
  }

  const std::string_view vkey =
      (state.vault_unlocked && state.vault_profile_key_hex.size() == 64)
          ? std::string_view(state.vault_profile_key_hex)
          : std::string_view{};

  auto read_maybe_encrypted = [&](const fs::path &p,
                                  std::string_view aad_label)
      -> std::optional<detail::json_val> {
    auto raw = detail::read_json_file(p);
    if (!raw)
      return std::nullopt;
    if (raw->type == detail::json_val::kind::obj_v) {
      if (const auto *enc = raw->get("pb_aead");
          enc && enc->as_string() && *enc->as_string() == "chacha20-poly1305") {
        if (vkey.empty())
          return std::nullopt;
        return vault::decrypt_profile_json(*raw, vkey, aad_label);
      }
    }
    return raw;
  };

  // 2. bookmarks.json
  if (const auto root = read_maybe_encrypted(dir / "bookmarks.json", "bookmarks");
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
    if (const auto root = read_maybe_encrypted(dir / "history.json", "history");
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
    if (const auto root = read_maybe_encrypted(dir / "session.json", "session");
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
          std::vector<std::string> restored_hist;
          if (const auto *harr = item.get("history");
              harr && harr->type == detail::json_val::kind::arr_v) {
            for (const auto &he : harr->arr) {
              if (he.as_string() && !he.as_string()->empty())
                restored_hist.push_back(*he.as_string());
            }
          }
          if (restored_hist.empty())
            restored_hist.push_back(url);
          std::size_t restored_hidx = restored_hist.size() - 1;
          if (const auto *hi = item.get("history_index"); hi && hi->as_int()) {
            const auto raw = *hi->as_int();
            if (raw >= 0 &&
                static_cast<std::size_t>(raw) < restored_hist.size())
              restored_hidx = static_cast<std::size_t>(raw);
          }
          restored.push_back(tab{
              .id = {next_id++},
              .title = (t && t->as_string() && !t->as_string()->empty())
                           ? *t->as_string()
                           : url,
              .url = url,
              .history = std::move(restored_hist),
              .history_index = restored_hidx,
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
  prefs_json += "  \"ephemeral_engine_cache\": " + bstr(state.prefs.ephemeral_engine_cache) + ",\n";
  prefs_json += "  \"primary_password_enabled\": " + bstr(state.prefs.primary_password_enabled) + ",\n";
  prefs_json += "  \"isolate_nss_certdb\": " + bstr(state.prefs.isolate_nss_certdb) + ",\n";
  prefs_json += "  \"fp_resist_fingerprinting\": " + bstr(state.prefs.fp_resist_fingerprinting) + ",\n";
  prefs_json += "  \"fp_canvas_noise\": " + bstr(state.prefs.fp_canvas_noise) + ",\n";
  prefs_json += "  \"fp_webgl_mask\": " + bstr(state.prefs.fp_webgl_mask) + ",\n";
  prefs_json += "  \"fp_audio_noise\": " + bstr(state.prefs.fp_audio_noise) + ",\n";
  prefs_json += "  \"fp_cap_hardware\": " + bstr(state.prefs.fp_cap_hardware) + ",\n";
  prefs_json += "  \"fp_spoof_timezone_utc\": " + bstr(state.prefs.fp_spoof_timezone_utc) + ",\n";
  prefs_json += "  \"fp_letterboxing\": " + bstr(state.prefs.fp_letterboxing) + ",\n";
  prefs_json += "  \"image_block_all\": " + bstr(state.prefs.image_block_all) + ",\n";
  prefs_json += "  \"image_block_webp\": " + bstr(state.prefs.image_block_webp) + ",\n";
  prefs_json += "  \"image_block_avif\": " + bstr(state.prefs.image_block_avif) + ",\n";
  prefs_json += "  \"image_block_gif\": " + bstr(state.prefs.image_block_gif) + ",\n";
  prefs_json += "  \"image_block_svg\": " + bstr(state.prefs.image_block_svg) + ",\n";
  prefs_json += "  \"image_block_png\": " + bstr(state.prefs.image_block_png) + ",\n";
  prefs_json += "  \"image_block_jpeg\": " + bstr(state.prefs.image_block_jpeg) + ",\n";
  prefs_json += "  \"image_block_bmp_ico\": " + bstr(state.prefs.image_block_bmp_ico) + ",\n";
  prefs_json += "  \"image_filter_strip_accept\": " + bstr(state.prefs.image_filter_strip_accept) + ",\n";
  prefs_json += "  \"image_blocked_extensions\": " + detail::escape_json(state.prefs.image_blocked_extensions) + ",\n";
  prefs_json += "  \"block_local_network_access\": " + bstr(state.prefs.block_local_network_access) + ",\n";
  prefs_json += "  \"block_speculation_prefetch\": " + bstr(state.prefs.block_speculation_prefetch) + ",\n";
  prefs_json += "  \"harden_tls_hsts_altsvc\": " + bstr(state.prefs.harden_tls_hsts_altsvc) + ",\n";
  prefs_json += "  \"proxy_fail_closed\": " + bstr(state.prefs.proxy_fail_closed) + ",\n";
  prefs_json += "  \"strip_tracking_params\": " + bstr(state.prefs.strip_tracking_params) + ",\n";
  prefs_json += "  \"block_bounce_tracking\": " + bstr(state.prefs.block_bounce_tracking) + ",\n";
  prefs_json += "  \"container_proxy_personal\": " + detail::escape_json(state.prefs.container_proxy_personal) + ",\n";
  prefs_json += "  \"container_proxy_work\": " + detail::escape_json(state.prefs.container_proxy_work) + ",\n";
  prefs_json += "  \"container_proxy_banking\": " + detail::escape_json(state.prefs.container_proxy_banking) + ",\n";
  prefs_json += "  \"container_proxy_shopping\": " + detail::escape_json(state.prefs.container_proxy_shopping) + ",\n";
  prefs_json += "  \"sqlite_secure_delete\": " + bstr(state.prefs.sqlite_secure_delete) + ",\n";
  prefs_json += "  \"block_service_workers\": " + bstr(state.prefs.block_service_workers) + ",\n";
  prefs_json += "  \"jit_default_disabled\": " + bstr(state.prefs.jit_default_disabled) + ",\n";
  prefs_json += "  \"webgl_default_disabled\": " + bstr(state.prefs.webgl_default_disabled) + ",\n";
  prefs_json += "  \"jit_allowlist\": " + detail::escape_json(state.prefs.jit_allowlist) + ",\n";
  prefs_json += "  \"webgl_allowlist\": " + detail::escape_json(state.prefs.webgl_allowlist) + ",\n";
  prefs_json += "  \"matrix_firewall_enabled\": " + bstr(state.prefs.matrix_firewall_enabled) + ",\n";
  prefs_json += "  \"matrix_block_mask\": " + std::to_string(state.prefs.matrix_block_mask) + ",\n";
  prefs_json += "  \"matrix_allowlist\": " + detail::escape_json(state.prefs.matrix_allowlist) + ",\n";
  prefs_json += "  \"freeze_background_tabs\": " + bstr(state.prefs.freeze_background_tabs) + ",\n";
  prefs_json += "  \"block_compression_dict\": " + bstr(state.prefs.block_compression_dict) + ",\n";
  prefs_json += "  \"strip_auth_on_redirect\": " + bstr(state.prefs.strip_auth_on_redirect) + ",\n";
  prefs_json += "  \"block_csp_reports\": " + bstr(state.prefs.block_csp_reports) + ",\n";
  prefs_json += "  \"block_origin_trials\": " + bstr(state.prefs.block_origin_trials) + ",\n";
  prefs_json += "  \"block_external_protocols\": " + bstr(state.prefs.block_external_protocols) + ",\n";
  prefs_json += "  \"block_mixed_content\": " + bstr(state.prefs.block_mixed_content) + ",\n";
  prefs_json += "  \"offline_mode\": " + bstr(state.prefs.offline_mode) + ",\n";
  prefs_json += "  \"container_auto_purge\": " + bstr(state.prefs.container_auto_purge) + ",\n";
  prefs_json += "  \"force_nosniff\": " + bstr(state.prefs.force_nosniff) + ",\n";
  prefs_json += "  \"webrtc_hard_disable\": " + bstr(state.prefs.webrtc_hard_disable) + ",\n";
  prefs_json += "  \"disable_ipv6\": " + bstr(state.prefs.disable_ipv6) + ",\n";
  prefs_json += "  \"block_dns_rebinding\": " + bstr(state.prefs.block_dns_rebinding) + ",\n";
  prefs_json += "  \"block_storage_access_api\": " + bstr(state.prefs.block_storage_access_api) + ",\n";
  prefs_json += "  \"block_clipboard_read\": " + bstr(state.prefs.block_clipboard_read) + ",\n";
  prefs_json += "  \"strip_3p_etag\": " + bstr(state.prefs.strip_3p_etag) + ",\n";
  prefs_json += "  \"enforce_coop_same_origin\": " + bstr(state.prefs.enforce_coop_same_origin) + ",\n";
  prefs_json += "  \"block_url_credentials\": " + bstr(state.prefs.block_url_credentials) + ",\n";
  prefs_json += "  \"tls_min_1_3\": " + bstr(state.prefs.tls_min_1_3) + ",\n";
  prefs_json += "  \"cookie_max_days\": " + std::to_string(state.prefs.cookie_max_days) + ",\n";
  prefs_json += "  \"disable_shared_array_buffer\": " + bstr(state.prefs.disable_shared_array_buffer) + ",\n";
  prefs_json += "  \"disable_wasm_simd_gc\": " + bstr(state.prefs.disable_wasm_simd_gc) + ",\n";
  prefs_json += "  \"disable_media_preload\": " + bstr(state.prefs.disable_media_preload) + ",\n";
  prefs_json += "  \"block_mixed_forms\": " + bstr(state.prefs.block_mixed_forms) + ",\n";
  prefs_json += "  \"mask_os_window_title\": " + bstr(state.prefs.mask_os_window_title) + ",\n";
  prefs_json += "  \"v8_max_heap_mb\": " + std::to_string(state.prefs.v8_max_heap_mb) + ",\n";
  prefs_json += "  \"disallow_cross_site_referrer_relax\": " + bstr(state.prefs.disallow_cross_site_referrer_relax) + ",\n";
  prefs_json += "  \"disable_disk_code_cache\": " + bstr(state.prefs.disable_disk_code_cache) + ",\n";
  prefs_json += "  \"storage_quota_cap_mb\": " + std::to_string(state.prefs.storage_quota_cap_mb) + ",\n";
  prefs_json += "  \"disable_media_capture_stream\": " + bstr(state.prefs.disable_media_capture_stream) + ",\n";
  prefs_json += "  \"disable_pointer_lock\": " + bstr(state.prefs.disable_pointer_lock) + ",\n";
  prefs_json += "  \"block_back_hijack_beforeunload\": " + bstr(state.prefs.block_back_hijack_beforeunload) + ",\n";
  prefs_json += "  \"force_allow_paste\": " + bstr(state.prefs.force_allow_paste) + ",\n";
  prefs_json += "  \"force_context_menu\": " + bstr(state.prefs.force_context_menu) + ",\n";
  prefs_json += "  \"remote_fonts_mode\": " + std::to_string(state.prefs.remote_fonts_mode) + ",\n";
  prefs_json += "  \"inject_upgrade_insecure_requests\": " + bstr(state.prefs.inject_upgrade_insecure_requests) + ",\n";
  prefs_json += "  \"inject_baseline_csp\": " + bstr(state.prefs.inject_baseline_csp) + ",\n";
  prefs_json += "  \"strip_http_link_preload\": " + bstr(state.prefs.strip_http_link_preload) + ",\n";
  prefs_json += "  \"disable_ws_deflate\": " + bstr(state.prefs.disable_ws_deflate) + ",\n";
  prefs_json += "  \"strip_pac_url_path\": " + bstr(state.prefs.strip_pac_url_path) + ",\n";
  prefs_json += "  \"spoof_navigator_online\": " + bstr(state.prefs.spoof_navigator_online) + ",\n";
  prefs_json += "  \"disable_eme\": " + bstr(state.prefs.disable_eme) + ",\n";
  prefs_json += "  \"disable_cookie_store\": " + bstr(state.prefs.disable_cookie_store) + ",\n";
  prefs_json += "  \"disable_cross_tab_sync\": " + bstr(state.prefs.disable_cross_tab_sync) + ",\n";
  prefs_json += "  \"disable_fullscreen_api\": " + bstr(state.prefs.disable_fullscreen_api) + ",\n";
  prefs_json += "  \"disable_video_pip\": " + bstr(state.prefs.disable_video_pip) + ",\n";
  prefs_json += "  \"android_bottom_toolbar\": " + bstr(state.prefs.android_bottom_toolbar) + ",\n";
  prefs_json += "  \"librejs_mode\": " + std::to_string(state.prefs.librejs_mode) + ",\n";
  prefs_json += "  \"reader_mode\": " + bstr(state.prefs.reader_mode) + ",\n";
  prefs_json += "  \"security_preset\": " + std::to_string(state.prefs.security_preset) + "\n";
  prefs_json += "}\n";
  if (!detail::write_atomic_file(dir / "prefs.json", prefs_json))
    return false;

  // Never overwrite AEAD-encrypted files with plaintext while vault is locked.
  if (state.vault_present && !state.vault_unlocked)
    return true;

  const auto write_maybe_encrypted = [&](const fs::path &p,
                                         std::string_view plain,
                                         std::string_view aad_label) -> bool {
    if (state.vault_unlocked && state.vault_profile_key_hex.size() == 64) {
      if (const auto enc = vault::encrypt_profile_json(
              plain, state.vault_profile_key_hex, aad_label)) {
        return detail::write_atomic_file(p, *enc);
      }
      return false;
    }
    return detail::write_atomic_file(p, plain);
  };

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
  if (!write_maybe_encrypted(dir / "bookmarks.json", bm_json, "bookmarks"))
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
  if (!write_maybe_encrypted(dir / "history.json", hist_json, "history"))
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
  return write_maybe_encrypted(dir / "session.json", sess_json, "session");
}

// Standard Netscape/Firefox/LibreWolf Bookmarks HTML Export & Import.
[[nodiscard]] inline bool
export_bookmarks_html(const fs::path &out_path,
                      const std::vector<bookmark_item> &bookmarks) {
  auto html_esc = [](std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
      if (c == '&') out += "&amp;";
      else if (c == '<') out += "&lt;";
      else if (c == '>') out += "&gt;";
      else if (c == '"') out += "&quot;";
      else out.push_back(c);
    }
    return out;
  };
  std::string html =
      "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
      "<!-- Exported by Progressive Browser (AGPL-3.0-only) -->\n"
      "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
      "<TITLE>Bookmarks</TITLE>\n"
      "<H1>Bookmarks</H1>\n<DL><p>\n";
  for (const auto &bm : bookmarks) {
    html += "    <DT><A HREF=\"" + html_esc(bm.url) + "\">" +
            html_esc(bm.title) + "</A>\n";
  }
  html += "</DL><p>\n";
  return detail::write_atomic_file(out_path, html);
}

[[nodiscard]] inline int
import_bookmarks_html(const fs::path &in_path,
                      std::vector<bookmark_item> &bookmarks) {
  std::ifstream in(in_path, std::ios::binary);
  if (!in)
    return -1;
  std::string src((std::istreambuf_iterator<char>(in)),
                  std::istreambuf_iterator<char>());
  auto unesc = [](std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
      if (s[i] == '&') {
        if (s.substr(i, 5) == "&amp;") { out.push_back('&'); i += 4; continue; }
        if (s.substr(i, 4) == "&lt;") { out.push_back('<'); i += 3; continue; }
        if (s.substr(i, 4) == "&gt;") { out.push_back('>'); i += 3; continue; }
        if (s.substr(i, 6) == "&quot;") { out.push_back('"'); i += 5; continue; }
        if (s.substr(i, 5) == "&#39;") { out.push_back('\''); i += 4; continue; }
      }
      out.push_back(s[i]);
    }
    return out;
  };
  auto tolower_ascii = [](char c) -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  };
  int added = 0;
  std::size_t pos = 0;
  while (pos < src.size()) {
    const std::size_t lt = src.find('<', pos);
    if (lt == std::string::npos)
      break;
    const std::size_t gt = src.find('>', lt + 1);
    if (gt == std::string::npos)
      break;
    const std::string_view tag =
        std::string_view(src).substr(lt + 1, gt - lt - 1);
    if (tag.size() >= 2 && (tag[0] == 'A' || tag[0] == 'a') &&
        (tag[1] == ' ' || tag[1] == '\t')) {
      std::string lower_tag(tag.size(), '\0');
      for (std::size_t k = 0; k < tag.size(); ++k)
        lower_tag[k] = tolower_ascii(tag[k]);
      const std::size_t hp = lower_tag.find("href=");
      if (hp != std::string::npos && hp + 6 < tag.size()) {
        const char q = tag[hp + 5];
        if (q == '"' || q == '\'') {
          const std::size_t hend = tag.find(q, hp + 6);
          if (hend != std::string::npos) {
            std::string url = unesc(tag.substr(hp + 6, hend - (hp + 6)));
            if (url.starts_with("https://") || url.starts_with("http://")) {
              std::size_t close_a = src.find("</", gt + 1);
              std::string title =
                  (close_a != std::string::npos && close_a > gt + 1)
                      ? unesc(std::string_view(src).substr(gt + 1, close_a - gt - 1))
                      : url;
              if (title.empty())
                title = url;
              bool dup = false;
              for (const auto &ex : bookmarks)
                if (ex.url == url) {
                  dup = true;
                  break;
                }
              if (!dup) {
                bookmarks.push_back(bookmark_item{std::move(title), std::move(url)});
                ++added;
              }
            }
          }
        }
      }
    }
    pos = gt + 1;
  }
  return added;
}

// ============================================================================
// Autonomous Local Primary Password Vault (Zero OS Keyring / Firefox key4.db
// equivalent): pure C++26 SHA-256 + HMAC-SHA256 + PBKDF2-HMAC-SHA256 (310k) +
// RFC 8439 ChaCha20-Poly1305 AEAD stored in <profile_dir>/vault.pbenc (0600).
// ============================================================================
namespace vault {

inline constexpr std::uint32_t kDefaultPbkdf2Iterations = 310000u;

inline void secure_zero(void *ptr, std::size_t n) noexcept {
  volatile auto *p = static_cast<volatile unsigned char *>(ptr);
  for (std::size_t i = 0; i < n; ++i)
    p[i] = 0;
}

inline void secure_zero_str(std::string &s) noexcept {
  if (!s.empty())
    secure_zero(s.data(), s.size());
  s.clear();
}

[[nodiscard]] inline bool random_bytes(std::span<std::uint8_t> out) {
  std::ifstream rng("/dev/urandom", std::ios::binary);
  if (!rng)
    return false;
  rng.read(reinterpret_cast<char *>(out.data()),
           static_cast<std::streamsize>(out.size()));
  return rng.gcount() == static_cast<std::streamsize>(out.size());
}

[[nodiscard]] inline std::string to_hex(std::span<const std::uint8_t> data) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(data.size() * 2);
  for (std::uint8_t b : data) {
    out.push_back(kHex[(b >> 4) & 0xFu]);
    out.push_back(kHex[b & 0xFu]);
  }
  return out;
}

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>>
from_hex(std::string_view hex) {
  if ((hex.size() & 1u) != 0u)
    return std::nullopt;
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::vector<std::uint8_t> out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const int hi = nibble(hex[i]);
    const int lo = nibble(hex[i + 1]);
    if (hi < 0 || lo < 0)
      return std::nullopt;
    out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
  }
  return out;
}

[[nodiscard]] inline bool ct_equal(std::span<const std::uint8_t> a,
                                   std::span<const std::uint8_t> b) noexcept {
  if (a.size() != b.size())
    return false;
  std::uint8_t diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    diff |= static_cast<std::uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

[[nodiscard]] inline std::uint32_t load_le32(const std::uint8_t *p) noexcept {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void store_le32(std::uint8_t *p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::uint8_t>(v & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void store_le64(std::uint8_t *p, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i)
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
}

[[nodiscard]] inline std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
  return (x >> n) | (x << (32u - n));
}

[[nodiscard]] inline std::uint32_t rotl32(std::uint32_t x, unsigned n) noexcept {
  return (x << n) | (x >> (32u - n));
}

// FIPS 180-4 SHA-256
struct sha256_ctx {
  std::array<std::uint32_t, 8> h{
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };
  std::array<std::uint8_t, 64> buf{};
  std::size_t buf_len = 0;
  std::uint64_t total_bytes = 0;

  void compress(const std::uint8_t block[64]) noexcept {
    static constexpr std::array<std::uint32_t, 64> kK{
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
        0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
        0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
        0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
        0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
        0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
        0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
        0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
        0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const std::uint32_t s0 =
          rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 =
          rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (std::size_t i = 0; i < 64; ++i) {
      const std::uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
      const std::uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  void update(std::span<const std::uint8_t> data) noexcept {
    total_bytes += data.size();
    std::size_t off = 0;
    if (buf_len > 0) {
      const std::size_t take = std::min(data.size(), 64 - buf_len);
      std::memcpy(buf.data() + buf_len, data.data(), take);
      buf_len += take;
      off += take;
      if (buf_len == 64) {
        compress(buf.data());
        buf_len = 0;
      }
    }
    while (off + 64 <= data.size()) {
      compress(data.data() + off);
      off += 64;
    }
    if (off < data.size()) {
      buf_len = data.size() - off;
      std::memcpy(buf.data(), data.data() + off, buf_len);
    }
  }

  [[nodiscard]] std::array<std::uint8_t, 32> finish() noexcept {
    const std::uint64_t bit_len = total_bytes * 8u;
    buf[buf_len++] = 0x80u;
    if (buf_len > 56) {
      std::memset(buf.data() + buf_len, 0, 64 - buf_len);
      compress(buf.data());
      buf_len = 0;
    }
    std::memset(buf.data() + buf_len, 0, 56 - buf_len);
    for (int i = 0; i < 8; ++i)
      buf[56 + i] = static_cast<std::uint8_t>((bit_len >> ((7 - i) * 8)) & 0xFFu);
    compress(buf.data());
    std::array<std::uint8_t, 32> out{};
    for (std::size_t i = 0; i < 8; ++i) {
      out[i * 4 + 0] = static_cast<std::uint8_t>((h[i] >> 24) & 0xFFu);
      out[i * 4 + 1] = static_cast<std::uint8_t>((h[i] >> 16) & 0xFFu);
      out[i * 4 + 2] = static_cast<std::uint8_t>((h[i] >> 8) & 0xFFu);
      out[i * 4 + 3] = static_cast<std::uint8_t>(h[i] & 0xFFu);
    }
    return out;
  }
};

[[nodiscard]] inline std::array<std::uint8_t, 32>
sha256(std::span<const std::uint8_t> data) noexcept {
  sha256_ctx ctx;
  ctx.update(data);
  return ctx.finish();
}

// RFC 2104 HMAC-SHA256
[[nodiscard]] inline std::array<std::uint8_t, 32>
hmac_sha256(std::span<const std::uint8_t> key,
            std::span<const std::uint8_t> msg) noexcept {
  std::array<std::uint8_t, 64> k_pad{};
  if (key.size() > 64) {
    const auto kh = sha256(key);
    std::memcpy(k_pad.data(), kh.data(), 32);
  } else {
    std::memcpy(k_pad.data(), key.data(), key.size());
  }
  std::array<std::uint8_t, 64> i_pad{};
  std::array<std::uint8_t, 64> o_pad{};
  for (std::size_t i = 0; i < 64; ++i) {
    i_pad[i] = static_cast<std::uint8_t>(k_pad[i] ^ 0x36u);
    o_pad[i] = static_cast<std::uint8_t>(k_pad[i] ^ 0x5cu);
  }
  sha256_ctx inner;
  inner.update(i_pad);
  inner.update(msg);
  auto ih = inner.finish();

  sha256_ctx outer;
  outer.update(o_pad);
  outer.update(ih);
  auto res = outer.finish();
  secure_zero(k_pad.data(), k_pad.size());
  secure_zero(i_pad.data(), i_pad.size());
  secure_zero(o_pad.data(), o_pad.size());
  secure_zero(ih.data(), ih.size());
  return res;
}

// RFC 2898 PBKDF2-HMAC-SHA256 -> 32-byte key
[[nodiscard]] inline std::array<std::uint8_t, 32>
pbkdf2_hmac_sha256(std::string_view password,
                   std::span<const std::uint8_t> salt,
                   std::uint32_t iterations) {
  const std::span<const std::uint8_t> pw(
      reinterpret_cast<const std::uint8_t *>(password.data()), password.size());
  // Precompute ipad/opad SHA-256 midstates for fast inner loop.
  std::array<std::uint8_t, 64> k_pad{};
  if (pw.size() > 64) {
    const auto kh = sha256(pw);
    std::memcpy(k_pad.data(), kh.data(), 32);
  } else if (!pw.empty()) {
    std::memcpy(k_pad.data(), pw.data(), pw.size());
  }
  std::array<std::uint8_t, 64> i_pad{}, o_pad{};
  for (std::size_t i = 0; i < 64; ++i) {
    i_pad[i] = static_cast<std::uint8_t>(k_pad[i] ^ 0x36u);
    o_pad[i] = static_cast<std::uint8_t>(k_pad[i] ^ 0x5cu);
  }
  sha256_ctx base_in, base_out;
  base_in.update(i_pad);
  base_out.update(o_pad);

  auto fast_hmac = [&](std::span<const std::uint8_t> msg) {
    sha256_ctx ci = base_in;
    ci.update(msg);
    const auto ih = ci.finish();
    sha256_ctx co = base_out;
    co.update(ih);
    return co.finish();
  };

  std::vector<std::uint8_t> salt_be(salt.size() + 4);
  if (!salt.empty())
    std::memcpy(salt_be.data(), salt.data(), salt.size());
  salt_be[salt.size() + 0] = 0;
  salt_be[salt.size() + 1] = 0;
  salt_be[salt.size() + 2] = 0;
  salt_be[salt.size() + 3] = 1;

  auto u = fast_hmac(salt_be);
  auto t = u;
  for (std::uint32_t i = 1; i < iterations; ++i) {
    u = fast_hmac(u);
    for (std::size_t j = 0; j < 32; ++j)
      t[j] ^= u[j];
  }
  secure_zero(k_pad.data(), k_pad.size());
  secure_zero(i_pad.data(), i_pad.size());
  secure_zero(o_pad.data(), o_pad.size());
  secure_zero(u.data(), u.size());
  return t;
}

// RFC 8439 ChaCha20 block & stream XOR
inline void chacha20_block(const std::array<std::uint8_t, 32> &key,
                           std::uint32_t counter,
                           const std::array<std::uint8_t, 12> &nonce,
                           std::uint8_t out[64]) noexcept {
  std::uint32_t st[16] = {
      0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
      load_le32(key.data() + 0),  load_le32(key.data() + 4),
      load_le32(key.data() + 8),  load_le32(key.data() + 12),
      load_le32(key.data() + 16), load_le32(key.data() + 20),
      load_le32(key.data() + 24), load_le32(key.data() + 28),
      counter,
      load_le32(nonce.data() + 0), load_le32(nonce.data() + 4),
      load_le32(nonce.data() + 8),
  };
  std::uint32_t x[16];
  std::memcpy(x, st, sizeof(st));
  auto qr = [&](int a, int b, int c, int d) {
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 16);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 12);
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 8);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 7);
  };
  for (int i = 0; i < 10; ++i) {
    qr(0, 4, 8, 12); qr(1, 5, 9, 13); qr(2, 6, 10, 14); qr(3, 7, 11, 15);
    qr(0, 5, 10, 15); qr(1, 6, 11, 12); qr(2, 7, 8, 13); qr(3, 4, 9, 14);
  }
  for (int i = 0; i < 16; ++i)
    store_le32(out + i * 4, x[i] + st[i]);
  secure_zero(st, sizeof(st));
  secure_zero(x, sizeof(x));
}

inline void chacha20_xor(const std::array<std::uint8_t, 32> &key,
                         std::uint32_t counter,
                         const std::array<std::uint8_t, 12> &nonce,
                         std::span<const std::uint8_t> in,
                         std::span<std::uint8_t> out) noexcept {
  std::uint8_t ks[64];
  std::size_t off = 0;
  while (off < in.size()) {
    chacha20_block(key, counter++, nonce, ks);
    const std::size_t n = std::min<std::size_t>(64, in.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      out[off + i] = static_cast<std::uint8_t>(in[off + i] ^ ks[i]);
    off += n;
  }
  secure_zero(ks, sizeof(ks));
}

// RFC 8439 Poly1305 (5x26-bit limbs, portable & overflow-free)
struct poly1305_ctx {
  std::uint32_t r[5]{};
  std::uint32_t h[5]{};
  std::uint32_t pad[4]{};
  std::uint8_t buf[16]{};
  std::size_t leftover = 0;

  explicit poly1305_ctx(const std::uint8_t key[32]) noexcept {
    r[0] = (load_le32(key + 0)) & 0x03ffffffu;
    r[1] = (load_le32(key + 3) >> 2) & 0x03ffff03u;
    r[2] = (load_le32(key + 6) >> 4) & 0x03ffc0ffu;
    r[3] = (load_le32(key + 9) >> 6) & 0x03f03fffu;
    r[4] = (load_le32(key + 12) >> 8) & 0x000fffffu;
    pad[0] = load_le32(key + 16);
    pad[1] = load_le32(key + 20);
    pad[2] = load_le32(key + 24);
    pad[3] = load_le32(key + 28);
  }

  void block(const std::uint8_t m[16], bool is_final) noexcept {
    const std::uint32_t hibit = is_final ? 0u : (1u << 24);
    const std::uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r4 = r[4];
    const std::uint32_t s1 = r1 * 5u, s2 = r2 * 5u, s3 = r3 * 5u, s4 = r4 * 5u;
    std::uint32_t h0 = h[0] + (load_le32(m + 0) & 0x03ffffffu);
    std::uint32_t h1 = h[1] + ((load_le32(m + 3) >> 2) & 0x03ffffffu);
    std::uint32_t h2 = h[2] + ((load_le32(m + 6) >> 4) & 0x03ffffffu);
    std::uint32_t h3 = h[3] + ((load_le32(m + 9) >> 6) & 0x03ffffffu);
    std::uint32_t h4 = h[4] + ((load_le32(m + 12) >> 8) | hibit);

    std::uint64_t d0 = std::uint64_t(h0) * r0 + std::uint64_t(h1) * s4 +
                       std::uint64_t(h2) * s3 + std::uint64_t(h3) * s2 +
                       std::uint64_t(h4) * s1;
    std::uint64_t d1 = std::uint64_t(h0) * r1 + std::uint64_t(h1) * r0 +
                       std::uint64_t(h2) * s4 + std::uint64_t(h3) * s3 +
                       std::uint64_t(h4) * s2;
    std::uint64_t d2 = std::uint64_t(h0) * r2 + std::uint64_t(h1) * r1 +
                       std::uint64_t(h2) * r0 + std::uint64_t(h3) * s4 +
                       std::uint64_t(h4) * s3;
    std::uint64_t d3 = std::uint64_t(h0) * r3 + std::uint64_t(h1) * r2 +
                       std::uint64_t(h2) * r1 + std::uint64_t(h3) * r0 +
                       std::uint64_t(h4) * s4;
    std::uint64_t d4 = std::uint64_t(h0) * r4 + std::uint64_t(h1) * r3 +
                       std::uint64_t(h2) * r2 + std::uint64_t(h3) * r1 +
                       std::uint64_t(h4) * r0;

    std::uint32_t c = static_cast<std::uint32_t>(d0 >> 26);
    h0 = static_cast<std::uint32_t>(d0) & 0x03ffffffu;
    d1 += c;
    c = static_cast<std::uint32_t>(d1 >> 26);
    h1 = static_cast<std::uint32_t>(d1) & 0x03ffffffu;
    d2 += c;
    c = static_cast<std::uint32_t>(d2 >> 26);
    h2 = static_cast<std::uint32_t>(d2) & 0x03ffffffu;
    d3 += c;
    c = static_cast<std::uint32_t>(d3 >> 26);
    h3 = static_cast<std::uint32_t>(d3) & 0x03ffffffu;
    d4 += c;
    c = static_cast<std::uint32_t>(d4 >> 26);
    h4 = static_cast<std::uint32_t>(d4) & 0x03ffffffu;
    h0 += c * 5u;
    c = h0 >> 26;
    h0 &= 0x03ffffffu;
    h1 += c;

    h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
  }

  void update(std::span<const std::uint8_t> data) noexcept {
    std::size_t off = 0;
    if (leftover > 0) {
      const std::size_t take = std::min(data.size(), 16 - leftover);
      std::memcpy(buf + leftover, data.data(), take);
      leftover += take;
      off += take;
      if (leftover == 16) {
        block(buf, false);
        leftover = 0;
      }
    }
    while (off + 16 <= data.size()) {
      block(data.data() + off, false);
      off += 16;
    }
    if (off < data.size()) {
      leftover = data.size() - off;
      std::memcpy(buf, data.data() + off, leftover);
    }
  }

  void update_zero_pad(std::size_t len) noexcept {
    const std::size_t rem = len & 15u;
    if (rem != 0) {
      static constexpr std::uint8_t kZeros[16]{};
      update(std::span<const std::uint8_t>(kZeros, 16 - rem));
    }
  }

  [[nodiscard]] std::array<std::uint8_t, 16> finish() noexcept {
    if (leftover > 0) {
      buf[leftover++] = 1u;
      while (leftover < 16)
        buf[leftover++] = 0u;
      block(buf, true);
      leftover = 0;
    }
    std::uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
    std::uint32_t c = h1 >> 26; h1 &= 0x03ffffffu; h2 += c;
    c = h2 >> 26; h2 &= 0x03ffffffu; h3 += c;
    c = h3 >> 26; h3 &= 0x03ffffffu; h4 += c;
    c = h4 >> 26; h4 &= 0x03ffffffu; h0 += c * 5u;
    c = h0 >> 26; h0 &= 0x03ffffffu; h1 += c;

    std::uint32_t g0 = h0 + 5u; c = g0 >> 26; g0 &= 0x03ffffffu;
    std::uint32_t g1 = h1 + c;  c = g1 >> 26; g1 &= 0x03ffffffu;
    std::uint32_t g2 = h2 + c;  c = g2 >> 26; g2 &= 0x03ffffffu;
    std::uint32_t g3 = h3 + c;  c = g3 >> 26; g3 &= 0x03ffffffu;
    std::uint32_t g4 = h4 + c - (1u << 26);

    const std::uint32_t mask = (g4 >> 31) - 1u;
    const std::uint32_t nmask = ~mask;
    h0 = (h0 & nmask) | (g0 & mask);
    h1 = (h1 & nmask) | (g1 & mask);
    h2 = (h2 & nmask) | (g2 & mask);
    h3 = (h3 & nmask) | (g3 & mask);
    h4 = (h4 & nmask) | (g4 & mask);

    h0 = (h0) | (h1 << 26);
    h1 = (h1 >> 6) | (h2 << 20);
    h2 = (h2 >> 12) | (h3 << 14);
    h3 = (h3 >> 18) | (h4 << 8);

    std::uint64_t f = std::uint64_t(h0) + pad[0]; h0 = static_cast<std::uint32_t>(f);
    f = std::uint64_t(h1) + pad[1] + (f >> 32);   h1 = static_cast<std::uint32_t>(f);
    f = std::uint64_t(h2) + pad[2] + (f >> 32);   h2 = static_cast<std::uint32_t>(f);
    f = std::uint64_t(h3) + pad[3] + (f >> 32);   h3 = static_cast<std::uint32_t>(f);

    std::array<std::uint8_t, 16> mac{};
    store_le32(mac.data() + 0, h0);
    store_le32(mac.data() + 4, h1);
    store_le32(mac.data() + 8, h2);
    store_le32(mac.data() + 12, h3);
    return mac;
  }
};

// RFC 8439 Section 2.8 AEAD_CHACHA20_POLY1305
inline std::array<std::uint8_t, 16>
aead_compute_tag(const std::array<std::uint8_t, 32> &key,
                 const std::array<std::uint8_t, 12> &nonce,
                 std::span<const std::uint8_t> aad,
                 std::span<const std::uint8_t> ciphertext) noexcept {
  std::uint8_t otk[64];
  chacha20_block(key, 0u, nonce, otk);
  poly1305_ctx poly(otk);
  secure_zero(otk, sizeof(otk));
  if (!aad.empty()) {
    poly.update(aad);
    poly.update_zero_pad(aad.size());
  }
  if (!ciphertext.empty()) {
    poly.update(ciphertext);
    poly.update_zero_pad(ciphertext.size());
  }
  std::uint8_t lens[16];
  store_le64(lens, static_cast<std::uint64_t>(aad.size()));
  store_le64(lens + 8, static_cast<std::uint64_t>(ciphertext.size()));
  poly.update(lens);
  return poly.finish();
}

[[nodiscard]] inline std::pair<std::vector<std::uint8_t>,
                               std::array<std::uint8_t, 16>>
aead_encrypt(const std::array<std::uint8_t, 32> &key,
             const std::array<std::uint8_t, 12> &nonce,
             std::span<const std::uint8_t> aad,
             std::span<const std::uint8_t> plaintext) {
  std::vector<std::uint8_t> ct(plaintext.size());
  chacha20_xor(key, 1u, nonce, plaintext, ct);
  const auto tag = aead_compute_tag(key, nonce, aad, ct);
  return {std::move(ct), tag};
}

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>>
aead_decrypt(const std::array<std::uint8_t, 32> &key,
             const std::array<std::uint8_t, 12> &nonce,
             std::span<const std::uint8_t> aad,
             std::span<const std::uint8_t> ciphertext,
             const std::array<std::uint8_t, 16> &expected_tag) {
  const auto actual_tag = aead_compute_tag(key, nonce, aad, ciphertext);
  if (!ct_equal(actual_tag, expected_tag))
    return std::nullopt;
  std::vector<std::uint8_t> pt(ciphertext.size());
  chacha20_xor(key, 1u, nonce, ciphertext, pt);
  return pt;
}

// Runtime self-test against official FIPS 180-4, RFC 4231, RFC 6070, RFC 8439
// test vectors plus 1-bit ciphertext tamper detection.
[[nodiscard]] inline bool self_test() {
  // 1. FIPS 180-4 SHA-256("abc")
  const std::string_view abc = "abc";
  const auto h = sha256({reinterpret_cast<const std::uint8_t *>(abc.data()), 3});
  if (to_hex(h) !=
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
    return false;

  // 2. RFC 4231 Test Case 1 HMAC-SHA256
  std::array<std::uint8_t, 20> k1;
  k1.fill(0x0bu);
  const std::string_view d1 = "Hi There";
  const auto m1 = hmac_sha256(
      k1, {reinterpret_cast<const std::uint8_t *>(d1.data()), d1.size()});
  if (to_hex(m1) !=
      "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7")
    return false;

  // 3. PBKDF2-HMAC-SHA256("password", "salt", 2)
  const std::string_view s_salt = "salt";
  const auto dk = pbkdf2_hmac_sha256(
      "password",
      {reinterpret_cast<const std::uint8_t *>(s_salt.data()), s_salt.size()},
      2u);
  if (to_hex(dk) !=
      "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43")
    return false;

  // 4. RFC 8439 Section 2.8.2 AEAD_CHACHA20_POLY1305 (Sunscreen test vector)
  const auto key_v = from_hex(
      "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  const auto nonce_v = from_hex("070000004041424344454647");
  const auto aad_v = from_hex("50515253c0c1c2c3c4c5c6c7");
  const std::string_view pt_s =
      "Ladies and Gentlemen of the class of '99: If I could offer you only one "
      "tip for the future, sunscreen would be it.";
  if (!key_v || !nonce_v || !aad_v)
    return false;
  std::array<std::uint8_t, 32> key{};
  std::array<std::uint8_t, 12> nonce{};
  std::memcpy(key.data(), key_v->data(), 32);
  std::memcpy(nonce.data(), nonce_v->data(), 12);
  const std::span<const std::uint8_t> pt_span(
      reinterpret_cast<const std::uint8_t *>(pt_s.data()), pt_s.size());
  auto [ct, tag] = aead_encrypt(key, nonce, *aad_v, pt_span);
  if (to_hex(tag) != "1ae10b594f09e26a7e902ecbd0600691")
    return false;
  const auto dec = aead_decrypt(key, nonce, *aad_v, ct, tag);
  if (!dec || dec->size() != pt_span.size() ||
      std::memcmp(dec->data(), pt_span.data(), pt_span.size()) != 0)
    return false;
  // Tamper check: flipping 1 bit must fail authentication
  ct[0] ^= 0x01u;
  if (aead_decrypt(key, nonce, *aad_v, ct, tag).has_value())
    return false;

  // 5. Profile-at-rest AEAD envelope round-trip + tamper check
  {
    const std::string pkey_hex = to_hex(key);
    const std::string_view sample = "[{\"title\":\"FSF\",\"url\":\"https://fsf.org/\"}]";
    const std::string aad_s = "pb-profile-v1:selftest";
    const std::span<const std::uint8_t> aad_sp(
        reinterpret_cast<const std::uint8_t *>(aad_s.data()), aad_s.size());
    const std::span<const std::uint8_t> pt_sp(
        reinterpret_cast<const std::uint8_t *>(sample.data()), sample.size());
    auto [pct, ptag] = aead_encrypt(key, nonce, aad_sp, pt_sp);
    auto pdec = aead_decrypt(key, nonce, aad_sp, pct, ptag);
    if (!pdec || pdec->size() != sample.size() ||
        std::memcmp(pdec->data(), sample.data(), sample.size()) != 0)
      return false;
    std::string pstr(reinterpret_cast<const char *>(pdec->data()), pdec->size());
    detail::json_parser pp{pstr};
    detail::json_val pv;
    if (!pp.parse_value(pv) || pv.type != detail::json_val::kind::arr_v ||
        pv.arr.size() != 1 || pkey_hex.size() != 64)
      return false;
    ptag[0] ^= 0x80u;
    if (aead_decrypt(key, nonce, aad_sp, pct, ptag).has_value())
      return false;
  }
  return true;
}

inline constexpr std::string_view kVaultAad = "progressive-browser-vault-v1";

struct vault_payload {
  std::string profile_key_hex; // 64-hex (256-bit) autonomous os_crypt key
};

[[nodiscard]] inline fs::path vault_path(const std::string &profile_dir) {
  return fs::path(profile_dir) / "vault.pbenc";
}

[[nodiscard]] inline bool exists(const std::string &profile_dir) {
  if (profile_dir.empty())
    return false;
  std::error_code ec;
  return fs::is_regular_file(vault_path(profile_dir), ec);
}

[[nodiscard]] inline bool save(const std::string &profile_dir,
                               std::string_view primary_password,
                               vault_payload &payload,
                               std::uint32_t iterations = kDefaultPbkdf2Iterations) {
  if (profile_dir.empty() || primary_password.empty())
    return false;
  if (payload.profile_key_hex.size() != 64) {
    std::array<std::uint8_t, 32> raw_pk{};
    if (!random_bytes(raw_pk))
      return false;
    payload.profile_key_hex = to_hex(raw_pk);
    secure_zero(raw_pk.data(), raw_pk.size());
  }
  std::array<std::uint8_t, 16> salt{};
  std::array<std::uint8_t, 12> nonce{};
  if (!random_bytes(salt) || !random_bytes(nonce))
    return false;

  auto key = pbkdf2_hmac_sha256(primary_password, salt, iterations);
#if defined(__linux__)
  // Critique #54: pin derived vault key in RAM to prevent swap leakage.
  const bool key_locked = (::mlock(key.data(), key.size()) == 0);
#endif
  std::string plain =
      "{\"profile_key_hex\":" + detail::escape_json(payload.profile_key_hex) +
      "}";
  const std::span<const std::uint8_t> aad(
      reinterpret_cast<const std::uint8_t *>(kVaultAad.data()),
      kVaultAad.size());
  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
  const auto [ct, tag] = aead_encrypt(key, nonce, aad, pt);
  secure_zero(key.data(), key.size());
#if defined(__linux__)
  if (key_locked)
    (void)::munlock(key.data(), key.size());
#endif
  secure_zero_str(plain);

  std::string doc = "{\n";
  doc += "  \"version\": 1,\n";
  doc += "  \"kdf\": \"pbkdf2-hmac-sha256\",\n";
  doc += "  \"iterations\": " + std::to_string(iterations) + ",\n";
  doc += "  \"cipher\": \"chacha20-poly1305\",\n";
  doc += "  \"salt_hex\": " + detail::escape_json(to_hex(salt)) + ",\n";
  doc += "  \"nonce_hex\": " + detail::escape_json(to_hex(nonce)) + ",\n";
  doc += "  \"ciphertext_hex\": " + detail::escape_json(to_hex(ct)) + ",\n";
  doc += "  \"tag_hex\": " + detail::escape_json(to_hex(tag)) + "\n";
  doc += "}\n";
  return detail::write_atomic_file(vault_path(profile_dir), doc);
}

[[nodiscard]] inline std::optional<vault_payload>
unlock(const std::string &profile_dir, std::string_view primary_password) {
  if (profile_dir.empty() || primary_password.empty())
    return std::nullopt;
  const auto root = detail::read_json_file(vault_path(profile_dir));
  if (!root)
    return std::nullopt;
  const auto *iter_v = root->get("iterations");
  const auto *salt_v = root->get("salt_hex");
  const auto *nonce_v = root->get("nonce_hex");
  const auto *ct_v = root->get("ciphertext_hex");
  const auto *tag_v = root->get("tag_hex");
  if (!iter_v || !iter_v->as_int() || *iter_v->as_int() < 100000 ||
      *iter_v->as_int() > 5000000 ||
      !salt_v || !salt_v->as_string() || !nonce_v || !nonce_v->as_string() ||
      !ct_v || !ct_v->as_string() || !tag_v || !tag_v->as_string())
    return std::nullopt;

  const auto salt = from_hex(*salt_v->as_string());
  const auto nonce_vec = from_hex(*nonce_v->as_string());
  const auto ct = from_hex(*ct_v->as_string());
  const auto tag_vec = from_hex(*tag_v->as_string());
  if (!salt || salt->size() != 16 || !nonce_vec || nonce_vec->size() != 12 ||
      !ct || !tag_vec || tag_vec->size() != 16)
    return std::nullopt;

  std::array<std::uint8_t, 12> nonce{};
  std::array<std::uint8_t, 16> tag{};
  std::memcpy(nonce.data(), nonce_vec->data(), 12);
  std::memcpy(tag.data(), tag_vec->data(), 16);

  auto key = pbkdf2_hmac_sha256(primary_password, *salt,
                                static_cast<std::uint32_t>(*iter_v->as_int()));
#if defined(__linux__)
  const bool key_locked = (::mlock(key.data(), key.size()) == 0);
#endif
  const std::span<const std::uint8_t> aad(
      reinterpret_cast<const std::uint8_t *>(kVaultAad.data()),
      kVaultAad.size());
  auto pt = aead_decrypt(key, nonce, aad, *ct, tag);
  secure_zero(key.data(), key.size());
#if defined(__linux__)
  if (key_locked)
    (void)::munlock(key.data(), key.size());
#endif
  if (!pt)
    return std::nullopt;

  std::string plain(reinterpret_cast<const char *>(pt->data()), pt->size());
  secure_zero(pt->data(), pt->size());
  detail::json_parser parser{plain};
  detail::json_val parsed;
  const bool ok = parser.parse_value(parsed);
  secure_zero_str(plain);
  if (!ok)
    return std::nullopt;
  const auto *pk = parsed.get("profile_key_hex");
  if (!pk || !pk->as_string() || pk->as_string()->size() != 64)
    return std::nullopt;
  return vault_payload{.profile_key_hex = *pk->as_string()};
}

inline bool remove(const std::string &profile_dir) {
  if (profile_dir.empty())
    return false;
  std::error_code ec;
  fs::remove(fs::path(profile_dir) / ".pb-engine-key", ec);
  return fs::remove(vault_path(profile_dir), ec) || !ec;
}

// Writes the unlocked 64-hex profile key to <profile_dir>/.pb-engine-key (0600)
// so Stage 1b PosixKeyProvider can ingest it once and unlink immediately.
[[nodiscard]] inline std::string
export_engine_key_file(const std::string &profile_dir,
                       std::string_view profile_key_hex) {
  if (profile_dir.empty() || profile_key_hex.size() != 64)
    return {};
  const fs::path p = fs::path(profile_dir) / ".pb-engine-key";
  if (!detail::write_atomic_file(p, profile_key_hex))
    return {};
  return p.string();
}

// Encrypts a profile JSON file (bookmarks/history/session) at rest under the
// unlocked 256-bit vault profile key using RFC 8439 ChaCha20-Poly1305 AEAD.
[[nodiscard]] inline std::optional<std::string>
encrypt_profile_json(std::string_view plain_json,
                     std::string_view profile_key_hex,
                     std::string_view aad_label) {
  const auto key_v = from_hex(profile_key_hex);
  if (!key_v || key_v->size() != 32)
    return std::nullopt;
  std::array<std::uint8_t, 32> key{};
  std::memcpy(key.data(), key_v->data(), 32);
  std::array<std::uint8_t, 12> nonce{};
  if (!random_bytes(nonce)) {
    secure_zero(key.data(), key.size());
    return std::nullopt;
  }
  const std::string aad_str = "pb-profile-v1:" + std::string(aad_label);
  const std::span<const std::uint8_t> aad(
      reinterpret_cast<const std::uint8_t *>(aad_str.data()), aad_str.size());
  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(plain_json.data()),
      plain_json.size());
  auto [ct, tag] = aead_encrypt(key, nonce, aad, pt);
  secure_zero(key.data(), key.size());
  std::string out = "{\n";
  out += "  \"pb_aead\": \"chacha20-poly1305\",\n";
  out += "  \"nonce\": \"" + to_hex(nonce) + "\",\n";
  out += "  \"ct\": \"" + to_hex(ct) + "\",\n";
  out += "  \"tag\": \"" + to_hex(tag) + "\"\n";
  out += "}\n";
  return out;
}

[[nodiscard]] inline std::optional<detail::json_val>
decrypt_profile_json(const detail::json_val &root,
                     std::string_view profile_key_hex,
                     std::string_view aad_label) {
  const auto key_v = from_hex(profile_key_hex);
  if (!key_v || key_v->size() != 32)
    return std::nullopt;
  const auto *nv = root.get("nonce");
  const auto *cv = root.get("ct");
  const auto *tv = root.get("tag");
  if (!nv || !nv->as_string() || !cv || !cv->as_string() || !tv ||
      !tv->as_string())
    return std::nullopt;
  const auto nonce_v = from_hex(*nv->as_string());
  const auto ct_v = from_hex(*cv->as_string());
  const auto tag_v = from_hex(*tv->as_string());
  if (!nonce_v || nonce_v->size() != 12 || !ct_v || !tag_v ||
      tag_v->size() != 16)
    return std::nullopt;
  std::array<std::uint8_t, 32> key{};
  std::array<std::uint8_t, 12> nonce{};
  std::array<std::uint8_t, 16> tag{};
  std::memcpy(key.data(), key_v->data(), 32);
  std::memcpy(nonce.data(), nonce_v->data(), 12);
  std::memcpy(tag.data(), tag_v->data(), 16);
  const std::string aad_str = "pb-profile-v1:" + std::string(aad_label);
  const std::span<const std::uint8_t> aad(
      reinterpret_cast<const std::uint8_t *>(aad_str.data()), aad_str.size());
  auto pt = aead_decrypt(key, nonce, aad, *ct_v, tag);
  secure_zero(key.data(), key.size());
  if (!pt)
    return std::nullopt;
  std::string plain(reinterpret_cast<const char *>(pt->data()), pt->size());
  secure_zero(pt->data(), pt->size());
  detail::json_parser parser{plain};
  detail::json_val parsed;
  const bool ok = parser.parse_value(parsed);
  secure_zero_str(plain);
  return ok ? std::optional<detail::json_val>(std::move(parsed)) : std::nullopt;
}

} // namespace vault

// Zero-knowledge E2EE Profile Snapshot Backup & Restore (<profile>/pb-backup.pbenc):
// bundles all prefs + bookmarks under the unlocked 256-bit vault profile key
// with RFC 8439 ChaCha20-Poly1305 AEAD so users can sync across machines via
// Syncthing, Nextcloud, USB, or Git without trusting any cloud sync server.
[[nodiscard]] inline bool
export_encrypted_backup(const std::string &profile_dir,
                        const browser_state &state) {
  if (profile_dir.empty() || !state.vault_unlocked ||
      state.vault_profile_key_hex.size() != 64)
    return false;
  const fs::path dir(profile_dir);
  std::ifstream pin(dir / "prefs.json", std::ios::binary);
  if (!pin)
    return false;
  std::string prefs_raw((std::istreambuf_iterator<char>(pin)),
                        std::istreambuf_iterator<char>());
  if (prefs_raw.empty())
    return false;
  std::string bundle = "{\n  \"version\": 1,\n  \"prefs_raw\": " +
                       detail::escape_json(prefs_raw) + ",\n  \"bookmarks\": [\n";
  for (std::size_t i = 0; i < state.bookmarks.size(); ++i) {
    bundle += "    { \"title\": " + detail::escape_json(state.bookmarks[i].title) +
              ", \"url\": " + detail::escape_json(state.bookmarks[i].url) + " }";
    if (i + 1 < state.bookmarks.size())
      bundle.push_back(',');
    bundle.push_back('\n');
  }
  bundle += "  ]\n}\n";
  const auto enc = vault::encrypt_profile_json(
      bundle, state.vault_profile_key_hex, "encrypted-backup");
  vault::secure_zero_str(bundle);
  if (!enc)
    return false;
  return detail::write_atomic_file(dir / "pb-backup.pbenc", *enc);
}

// Returns >= 0 (count of merged bookmarks) on authenticated restore, or -1 on
// missing file / wrong vault key / Poly1305 authentication failure.
[[nodiscard]] inline int import_encrypted_backup(const std::string &profile_dir,
                                                 browser_state &state) {
  if (profile_dir.empty() || !state.vault_unlocked ||
      state.vault_profile_key_hex.size() != 64)
    return -1;
  const fs::path dir(profile_dir);
  const auto root = detail::read_json_file(dir / "pb-backup.pbenc");
  if (!root)
    return -1;
  const auto dec = vault::decrypt_profile_json(
      *root, state.vault_profile_key_hex, "encrypted-backup");
  if (!dec || dec->type != detail::json_val::kind::obj_v)
    return -1;
  if (const auto *pr = dec->get("prefs_raw"); pr && pr->as_string()) {
    detail::json_parser check{*pr->as_string()};
    detail::json_val parsed_prefs;
    if (check.parse_value(parsed_prefs) &&
        parsed_prefs.type == detail::json_val::kind::obj_v) {
      if (detail::write_atomic_file(dir / "prefs.json", *pr->as_string())) {
        (void)load_profile(profile_dir, state);
      }
    }
  }
  int added = 0;
  if (const auto *bms = dec->get("bookmarks");
      bms && bms->type == detail::json_val::kind::arr_v) {
    for (const auto &item : bms->arr) {
      const auto *t = item.get("title");
      const auto *u = item.get("url");
      if (!u || !u->as_string())
        continue;
      const std::string url = *u->as_string();
      if (!url.starts_with("https://") && !url.starts_with("http://"))
        continue;
      bool dup = false;
      for (const auto &ex : state.bookmarks) {
        if (ex.url == url) {
          dup = true;
          break;
        }
      }
      if (!dup) {
        state.bookmarks.push_back(bookmark_item{
            .title = (t && t->as_string() && !t->as_string()->empty())
                         ? *t->as_string()
                         : url,
            .url = url,
        });
        ++added;
      }
    }
  }
  return added;
}

} // namespace pb::storage
