#include "notifications.h"
#include "config.h"
#include "json.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_map>

namespace fs = std::filesystem;

namespace llock {

namespace {
// Decodes one valid UTF-8 codepoint starting at `pos`; returns false if invalid/truncated.
bool decodeUtf8One(std::string_view s, size_t pos, uint32_t &cp, size_t &len) {
  if (pos >= s.size())
    return false;
  unsigned char b0 = static_cast<unsigned char>(s[pos]);
  if (b0 < 0x80u) {
    cp = b0;
    len = 1;
    return true;
  }
  if ((b0 & 0xE0u) == 0xC0u) {
    if (pos + 1 >= s.size())
      return false;
    unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
    if ((b1 & 0xC0u) != 0x80u)
      return false;
    uint32_t v = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
    if (v < 0x80u)
      return false; // overlong
    cp = v;
    len = 2;
    return true;
  }
  if ((b0 & 0xF0u) == 0xE0u) {
    if (pos + 2 >= s.size())
      return false;
    unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
    unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u)
      return false;
    uint32_t v = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
    if (v < 0x800u || (v >= 0xD800u && v <= 0xDFFFu))
      return false; // overlong or surrogate
    cp = v;
    len = 3;
    return true;
  }
  if ((b0 & 0xF8u) == 0xF0u) {
    if (pos + 3 >= s.size())
      return false;
    unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
    unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
    unsigned char b3 = static_cast<unsigned char>(s[pos + 3]);
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u)
      return false;
    uint32_t v =
        ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
    if (v < 0x10000u || v > 0x10FFFFu)
      return false;
    cp = v;
    len = 4;
    return true;
  }
  return false;
}

std::string sanitizeIconSpec(std::string_view in) {
  std::string out = sanitizeUtf8SingleLine(in, 512);
  // Reject control sequences or obviously invalid relative traversal tricks? Keep valid paths.
  return out;
}
} // namespace

std::string sanitizeUtf8SingleLine(std::string_view in, size_t maxBytes) {
  if (maxBytes == 0)
    return "";
  std::string out;
  out.reserve(std::min(in.size(), maxBytes));
  bool prevSpace = true; // trims leading spaces naturally
  size_t i = 0;
  while (i < in.size()) {
    uint32_t cp = 0;
    size_t len = 0;
    if (!decodeUtf8One(in, i, cp, len)) {
      // Replace invalid byte with U+FFFD if it fits.
      if (out.size() + 3 > maxBytes)
        break;
      out.append("\xEF\xBF\xBD", 3);
      prevSpace = false;
      ++i;
      continue;
    }
    i += len;
    // Strip/replace C0 controls, DEL, and C1 controls (0x80..0x9F).
    if (cp < 0x20u || cp == 0x7Fu || (cp >= 0x80u && cp <= 0x9Fu)) {
      if (!prevSpace && out.size() + 1 <= maxBytes) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    if (cp == ' ') {
      if (!prevSpace && out.size() + 1 <= maxBytes) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    // Also guard against bidi override control characters (U+202A..U+202E, U+2066..U+2069).
    if ((cp >= 0x202Au && cp <= 0x202Eu) || (cp >= 0x2066u && cp <= 0x2069u))
      continue;
    if (out.size() + len > maxBytes)
      break;
    out.append(in.substr(i - len, len));
    prevSpace = false;
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

std::string extractMonogram(std::string_view utf8) {
  std::string clean = sanitizeUtf8SingleLine(utf8, 32);
  if (clean.empty())
    return "?";
  size_t i = 0;
  while (i < clean.size()) {
    uint32_t cp = 0;
    size_t len = 0;
    if (!decodeUtf8One(clean, i, cp, len)) {
      ++i;
      continue;
    }
    i += len;
    if (cp == ' ' || cp == 0xFFFDu)
      continue;
    if (cp < 0x80u) {
      char c = static_cast<char>(std::toupper(static_cast<unsigned char>(cp)));
      return std::string(1, c);
    }
    return clean.substr(i - len, len);
  }
  return "?";
}

std::string defaultNotificationStatePath() {
  const std::string candidates[] = {
      stateHome() + "/logical/notifications.json",
      cacheHome() + "/logical/notifications.json",
      cacheHome() + "/notifications/notifications.json",
  };
  std::error_code ec;
  for (const auto &p : candidates) {
    if (fs::is_regular_file(p, ec))
      return p;
  }
  return candidates[0];
}

std::string relativeAgeLabel(int64_t timestampMs, int64_t nowWallMs) {
  constexpr int64_t kMaxValidMs = 4102444800000LL; // 2100-01-01T00:00:00Z
  if (timestampMs <= 0 || nowWallMs <= 0 || timestampMs > kMaxValidMs)
    return "Now";
  if (timestampMs >= nowWallMs)
    return "Now";
  int64_t diffMs = nowWallMs - timestampMs;
  int64_t diffSec = diffMs / 1000;
  if (diffSec < 60)
    return "Now";
  if (diffSec < 3600)
    return std::to_string(diffSec / 60) + "m";
  if (diffSec < 86400)
    return std::to_string(diffSec / 3600) + "h";
  std::time_t tt = static_cast<std::time_t>(timestampMs / 1000);
  std::tm lt{};
  if (!localtime_r(&tt, &lt))
    return "Now";
  char buf[16];
  std::snprintf(buf, sizeof buf, "%02d/%02d", lt.tm_mday, lt.tm_mon + 1);
  return std::string(buf);
}

std::vector<NotifGroup> loadNotificationGroups(const std::string &path, int64_t nowWallMs,
                                               int maxAgeSec) {
  std::vector<NotifGroup> out;
  if (path.empty() || nowWallMs <= 0)
    return out;
  std::error_code ec;
  if (!fs::is_regular_file(path, ec))
    return out;

  constexpr size_t kMaxBytes = 512u * 1024u;
  constexpr size_t kMaxItems = 512u;
  constexpr size_t kMaxGroups = 64u;
  constexpr double kMaxValidMsD = 4.1e12; // ~year 2099

  std::ifstream f(path, std::ios::binary);
  if (!f)
    return out;
  auto fsz = fs::file_size(path, ec);
  if (ec || fsz == 0)
    return out;
  std::string text;
  text.reserve(std::min<size_t>(kMaxBytes, static_cast<size_t>(std::min<uintmax_t>(fsz, kMaxBytes))));
  char buf[8192];
  while (text.size() < kMaxBytes && f) {
    f.read(buf, static_cast<std::streamsize>(std::min<size_t>(sizeof buf, kMaxBytes - text.size())));
    std::streamsize got = f.gcount();
    if (got <= 0)
      break;
    text.append(buf, static_cast<size_t>(got));
  }

  Json root;
  if (!parseJson(text, root) || root.type != Json::Arr)
    return out;

  int64_t safeMaxAgeSec = std::clamp<int64_t>(maxAgeSec, 0, 86400 * 30);
  int64_t ageMs = safeMaxAgeSec * 1000LL;
  int64_t cutoff = (nowWallMs > ageMs) ? (nowWallMs - ageMs) : 0;
  int64_t futureGuard = (nowWallMs <= std::numeric_limits<int64_t>::max() - 60000LL)
                            ? (nowWallMs + 60000LL)
                            : std::numeric_limits<int64_t>::max();

  std::unordered_map<std::string, size_t> index;
  size_t scanned = 0;

  for (const auto &item : root.a) {
    if (++scanned > kMaxItems)
      break;
    if (item.type != Json::Obj)
      continue;
    const Json *t = item.find("time");
    if (!t || t->type != Json::Num || !std::isfinite(t->n) || t->n <= 0.0 || t->n > kMaxValidMsD)
      continue;
    int64_t ms = static_cast<int64_t>(t->n);
    if (ms < cutoff || ms > futureGuard)
      continue;

    // Deliberately ignore "summary", "body", "actions", "image":
    // lockscreen notifications are always redacted.
    const Json *an = item.find("appName");
    std::string app = (an && an->type == Json::Str) ? sanitizeUtf8SingleLine(an->s, 128) : "";
    if (app.empty())
      app = "System";
    const Json *ai = item.find("appIcon");
    std::string icon = (ai && ai->type == Json::Str) ? sanitizeIconSpec(ai->s) : "";

    auto it = index.find(app);
    if (it == index.end()) {
      if (out.size() >= kMaxGroups)
        continue;
      std::string mono = extractMonogram(app);
      index.emplace(app, out.size());
      out.push_back(NotifGroup{std::move(app), std::move(mono), std::move(icon), 1, ms, ""});
    } else {
      NotifGroup &g = out[it->second];
      if (g.count < 999999)
        ++g.count;
      if (ms >= g.latestMs) {
        g.latestMs = ms;
        if (!icon.empty())
          g.icon = std::move(icon);
      }
    }
  }

  for (auto &g : out)
    g.ageLabel = relativeAgeLabel(g.latestMs, nowWallMs);

  std::sort(out.begin(), out.end(), [](const NotifGroup &a, const NotifGroup &b) {
    if (a.latestMs != b.latestMs)
      return a.latestMs > b.latestMs;
    if (a.count != b.count)
      return a.count > b.count;
    return a.app < b.app;
  });
  return out;
}

std::vector<NotifGroup> NotificationSource::load(int64_t nowWallMs, int maxAgeSec) const {
  return loadNotificationGroups(path_.empty() ? defaultNotificationStatePath() : path_, nowWallMs,
                                maxAgeSec);
}

} // namespace llock
