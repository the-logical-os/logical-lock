// Pure XKB layout-code resolution helper (mirrors ii/services/HyprlandXkb.qml).
#pragma once
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace llock {

inline std::string trimView(std::string_view s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
    ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
    --e;
  return std::string(s.substr(b, e - b));
}

inline std::unordered_map<std::string, std::string> parseXkbBaseLst(std::string_view text) {
  std::unordered_map<std::string, std::string> map;
  std::string section;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    std::string_view line =
        (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
    std::string t = trimView(line);
    if (t.empty())
      continue;
    if (t[0] == '!') {
      section = trimView(std::string_view(t).substr(1));
      continue;
    }
    if (section != "layout" && section != "variant")
      continue;
    std::istringstream iss(t);
    std::string tok1;
    if (!(iss >> tok1))
      continue;
    if (section == "layout") {
      std::string rest;
      std::getline(iss, rest);
      std::string desc = trimView(rest);
      if (!desc.empty())
        map.emplace(desc, tok1);
    } else {
      std::string tok2;
      if (!(iss >> tok2))
        continue;
      std::string rest;
      std::getline(iss, rest);
      std::string desc = trimView(rest);
      if (!desc.empty()) {
        std::string lang = tok2;
        if (!lang.empty() && lang.back() == ':')
          lang.pop_back();
        map.emplace(desc, lang + "(" + tok1 + ")");
      }
    }
  }
  return map;
}

inline std::string loadAndResolveXkbCode(
    const std::string &layoutName,
    const std::unordered_map<std::string, std::string> &baseMap) {
  if (layoutName.empty())
    return "en";
  if (auto it = baseMap.find(layoutName); it != baseMap.end()) {
    // Strip variant suffix for compact toolbar code matching HyprlandXkb.qml style.
    const std::string &code = it->second;
    auto paren = code.find('(');
    return (paren != std::string::npos && paren > 0) ? code.substr(0, paren) : code;
  }
  // Common fallback: first two ASCII letters lowercased.
  std::string out;
  for (char c : layoutName) {
    if (std::isalpha(static_cast<unsigned char>(c))) {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
      if (out.size() == 2)
        break;
    }
  }
  return out.empty() ? "en" : out;
}

inline std::unordered_map<std::string, std::string> loadXkbBaseLstFile(
    const std::string &path = "/usr/share/X11/xkb/rules/base.lst") {
  std::ifstream f(path);
  if (!f)
    return {};
  std::stringstream ss;
  ss << f.rdbuf();
  return parseXkbBaseLst(ss.str());
}

} // namespace llock
