// Minimal JSON reader (objects, arrays, strings, numbers, bools, null).
#pragma once
#include <cctype>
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
    if (j && j->type == Num)
      return j->n;
    if (j && j->type == Bool)
      return j->b ? 1 : 0;
    return def;
  }
  bool boolean(std::string_view p, bool def) const {
    auto *j = path(p);
    if (j && j->type == Bool)
      return j->b;
    if (j && j->type == Num)
      return j->n != 0;
    return def;
  }
  // Depth-first search for the first string value stored under `key`.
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
  explicit JsonParser(std::string_view src) : s_(src) {}
  bool parse(Json &out) {
    ws();
    if (!value(out, 0))
      return false;
    ws();
    return true;
  }

private:
  std::string_view s_;
  size_t i_ = 0;

  void ws() {
    while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_])))
      ++i_;
  }
  bool lit(std::string_view w) {
    if (s_.substr(i_, w.size()) == w) {
      i_ += w.size();
      return true;
    }
    return false;
  }
  static void appendUtf8(std::string &o, unsigned cp) {
    if (cp < 0x80)
      o.push_back(char(cp));
    else if (cp < 0x800) {
      o.push_back(char(0xC0 | (cp >> 6)));
      o.push_back(char(0x80 | (cp & 0x3F)));
    } else {
      o.push_back(char(0xE0 | (cp >> 12)));
      o.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
      o.push_back(char(0x80 | (cp & 0x3F)));
    }
  }
  bool string(std::string &r) {
    if (i_ >= s_.size() || s_[i_] != '"')
      return false;
    ++i_;
    r.clear();
    while (i_ < s_.size()) {
      char c = s_[i_++];
      if (c == '"')
        return true;
      if (c != '\\') {
        r.push_back(c);
        continue;
      }
      if (i_ >= s_.size())
        return false;
      char e = s_[i_++];
      switch (e) {
      case 'n': r.push_back('\n'); break;
      case 't': r.push_back('\t'); break;
      case 'r': r.push_back('\r'); break;
      case 'b': r.push_back('\b'); break;
      case 'f': r.push_back('\f'); break;
      case 'u': {
        if (i_ + 4 > s_.size())
          return false;
        unsigned cp = static_cast<unsigned>(
            std::strtoul(std::string(s_.substr(i_, 4)).c_str(), nullptr, 16));
        i_ += 4;
        appendUtf8(r, cp);
        break;
      }
      default: r.push_back(e); break;
      }
    }
    return false;
  }
  bool value(Json &out, int depth) {
    if (depth > 32 || i_ >= s_.size())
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
    const char *start = s_.data() + i_;
    char *end = nullptr;
    double d = std::strtod(std::string(s_.substr(i_, 40)).c_str(), &end);
    size_t used = end - std::string(s_.substr(i_, 40)).c_str();
    (void)start;
    if (used == 0)
      return false;
    i_ += used;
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
