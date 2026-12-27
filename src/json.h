// Minimal hardened JSON reader (objects, arrays, strings, numbers, bools, null).
#pragma once
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace llock {

struct Json {
  enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;

  const Json *find(std::string_view key) const {
    if (type != Obj)
      return nullptr;
    for (auto &kv : o)
      if (kv.first == key)
        return &kv.second;
    return nullptr;
  }
  // Dotted path lookup: "clock.style".
  const Json *path(std::string_view p) const {
    const Json *cur = this;
    while (cur && !p.empty()) {
      auto dot = p.find('.');
      auto head = p.substr(0, dot);
      cur = cur->find(head);
      p = dot == std::string_view::npos ? std::string_view{} : p.substr(dot + 1);
    }
    return cur;
  }
  std::string str(std::string_view p, std::string def) const {
    auto *j = path(p);
    return j && j->type == Str ? j->s : def;
  }
  double num(std::string_view p, double def) const {
    auto *j = path(p);
    if (j && j->type == Num && std::isfinite(j->n))
      return j->n;
    if (j && j->type == Bool)
      return j->b ? 1.0 : 0.0;
    return def;
  }
  bool boolean(std::string_view p, bool def) const {
    auto *j = path(p);
    if (j && j->type == Bool)
      return j->b;
    if (j && j->type == Num && std::isfinite(j->n))
      return j->n != 0.0;
    return def;
  }
  // Depth-first search for the first value stored under `key`.
  const Json *deepFind(std::string_view key, int depth = 0) const {
    if (depth > 8)
      return nullptr;
    if (type == Obj) {
      for (auto &kv : o)
        if (kv.first == key)
          return &kv.second;
      for (auto &kv : o)
        if (auto *r = kv.second.deepFind(key, depth + 1))
          return r;
    }
    return nullptr;
  }
};

class JsonParser {
public:
  static constexpr size_t kMaxInputBytes = 2u * 1024u * 1024u;
  static constexpr size_t kMaxArrayItems = 8192u;
  static constexpr size_t kMaxObjectKeys = 2048u;
  static constexpr size_t kMaxStringBytes = 256u * 1024u;
  static constexpr int kMaxDepth = 32;

  explicit JsonParser(std::string_view src) : s_(src) {}
  bool parse(Json &out) {
    out = Json{};
    if (s_.empty() || s_.size() > kMaxInputBytes)
      return false;
    ws();
    if (!value(out, 0))
      return false;
    ws();
    return i_ == s_.size();
  }

private:
  std::string_view s_;
  size_t i_ = 0;

  void ws() {
    while (i_ < s_.size()) {
      char c = s_[i_];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        ++i_;
      else
        break;
    }
  }
  bool lit(std::string_view w) {
    if (s_.size() - i_ >= w.size() && s_.substr(i_, w.size()) == w) {
      i_ += w.size();
      return true;
    }
    return false;
  }
  static int hexVal(char c) {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
      return 10 + (c - 'A');
    return -1;
  }
  bool parseHex4(unsigned &cp) {
    if (s_.size() - i_ < 4)
      return false;
    unsigned v = 0;
    for (int k = 0; k < 4; ++k) {
      int d = hexVal(s_[i_ + size_t(k)]);
      if (d < 0)
        return false;
      v = (v << 4) | static_cast<unsigned>(d);
    }
    i_ += 4;
    cp = v;
    return true;
  }
  static void appendUtf8(std::string &o, unsigned cp) {
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
      // Replace NUL / lone surrogates / out-of-range code points with U+FFFD.
      o.push_back(static_cast<char>(0xEF));
      o.push_back(static_cast<char>(0xBF));
      o.push_back(static_cast<char>(0xBD));
    } else if (cp < 0x80u) {
      o.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
      o.push_back(static_cast<char>(0xC0u | (cp >> 6)));
      o.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
      o.push_back(static_cast<char>(0xE0u | (cp >> 12)));
      o.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      o.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
      o.push_back(static_cast<char>(0xF0u | (cp >> 18)));
      o.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
      o.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      o.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
  }
  bool string(std::string &r) {
    if (i_ >= s_.size() || s_[i_] != '"')
      return false;
    ++i_;
    r.clear();
    while (i_ < s_.size()) {
      unsigned char uc = static_cast<unsigned char>(s_[i_++]);
      if (uc == '"')
        return true;
      if (uc < 0x20u)
        return false; // unescaped control characters are invalid JSON
      if (r.size() >= kMaxStringBytes)
        return false;
      if (uc != '\\') {
        r.push_back(static_cast<char>(uc));
        continue;
      }
      if (i_ >= s_.size())
        return false;
      char e = s_[i_++];
      switch (e) {
      case '"': r.push_back('"'); break;
      case '\\': r.push_back('\\'); break;
      case '/': r.push_back('/'); break;
      case 'b': r.push_back('\b'); break;
      case 'f': r.push_back('\f'); break;
      case 'n': r.push_back('\n'); break;
      case 'r': r.push_back('\r'); break;
      case 't': r.push_back('\t'); break;
      case 'u': {
        unsigned cp = 0;
        if (!parseHex4(cp))
          return false;
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
          if (s_.size() - i_ >= 2 && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
            size_t save = i_;
            i_ += 2;
            unsigned low = 0;
            if (parseHex4(low) && low >= 0xDC00u && low <= 0xDFFFu) {
              cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
            } else {
              i_ = save;
            }
          }
        }
        appendUtf8(r, cp);
        break;
      }
      default:
        return false;
      }
    }
    return false;
  }
  bool number(double &out) {
    size_t start = i_;
    if (i_ < s_.size() && s_[i_] == '-')
      ++i_;
    if (i_ >= s_.size())
      return false;
    if (s_[i_] == '0') {
      ++i_;
    } else if (s_[i_] >= '1' && s_[i_] <= '9') {
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9')
        ++i_;
    } else {
      return false;
    }
    if (i_ < s_.size() && s_[i_] == '.') {
      ++i_;
      if (i_ >= s_.size() || s_[i_] < '0' || s_[i_] > '9')
        return false;
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9')
        ++i_;
    }
    if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
      ++i_;
      if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-'))
        ++i_;
      if (i_ >= s_.size() || s_[i_] < '0' || s_[i_] > '9')
        return false;
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9')
        ++i_;
    }
    size_t len = i_ - start;
    if (len == 0 || len > 128)
      return false;
    // Locale-independent JSON number parsing (immune to LC_NUMERIC=ru_RU/de_DE comma).
    double d = 0.0;
    const char *beg = s_.data() + start;
    const char *fin = beg + len;
    auto [ptr, ec] = std::from_chars(beg, fin, d);
    if (ec == std::errc::result_out_of_range) {
      // Allow extreme exponent underflow (e.g. 1e-400) -> 0.0, reject overflow (1e500, -1e500).
      std::string_view sv(beg, len);
      size_t epos = sv.find_first_of("eE");
      if (ptr == fin && epos != std::string_view::npos && epos + 1 < sv.size() &&
          sv[epos + 1] == '-') {
        out = 0.0;
        return true;
      }
      return false;
    }
    if (ec != std::errc{} || ptr != fin || !std::isfinite(d))
      return false;
    out = d;
    return true;
  }
  bool value(Json &out, int depth) {
    if (depth > kMaxDepth || i_ >= s_.size())
      return false;
    char c = s_[i_];
    if (c == '{') {
      ++i_;
      out.type = Json::Obj;
      ws();
      if (i_ < s_.size() && s_[i_] == '}') {
        ++i_;
        return true;
      }
      while (true) {
        if (out.o.size() >= kMaxObjectKeys)
          return false;
        ws();
        std::string k;
        if (!string(k))
          return false;
        ws();
        if (i_ >= s_.size() || s_[i_++] != ':')
          return false;
        ws();
        Json v;
        if (!value(v, depth + 1))
          return false;
        out.o.emplace_back(std::move(k), std::move(v));
        ws();
        if (i_ >= s_.size())
          return false;
        if (s_[i_] == ',') {
          ++i_;
          continue;
        }
        if (s_[i_] == '}') {
          ++i_;
          return true;
        }
        return false;
      }
    }
    if (c == '[') {
      ++i_;
      out.type = Json::Arr;
      ws();
      if (i_ < s_.size() && s_[i_] == ']') {
        ++i_;
        return true;
      }
      while (true) {
        if (out.a.size() >= kMaxArrayItems)
          return false;
        ws();
        Json v;
        if (!value(v, depth + 1))
          return false;
        out.a.push_back(std::move(v));
        ws();
        if (i_ >= s_.size())
          return false;
        if (s_[i_] == ',') {
          ++i_;
          continue;
        }
        if (s_[i_] == ']') {
          ++i_;
          return true;
        }
        return false;
      }
    }
    if (c == '"') {
      out.type = Json::Str;
      return string(out.s);
    }
    if (lit("true")) {
      out.type = Json::Bool;
      out.b = true;
      return true;
    }
    if (lit("false")) {
      out.type = Json::Bool;
      return true;
    }
    if (lit("null")) {
      out.type = Json::Null;
      return true;
    }
    double d = 0.0;
    if (!number(d))
      return false;
    out.type = Json::Num;
    out.n = d;
    return true;
  }
};

inline bool parseJson(std::string_view src, Json &out) {
  JsonParser p(src);
  return p.parse(out);
}

} // namespace llock
