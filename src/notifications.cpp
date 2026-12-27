#include "notifications.h"
#include "config.h"
#include "json.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace llock {

std::string defaultNotificationStatePath() {
  const std::string cache = cacheHome();
  std::error_code ec;
  if (fs::exists(cache + "/quickshell", ec))
    return cache + "/quickshell/notifications/notifications.json";
  return cache + "/notifications/notifications.json";
}

std::string relativeAgeLabel(int64_t timestampMs, int64_t nowWallMs) {
  if (timestampMs <= 0)
    return "Now";
  int64_t diffSec = (nowWallMs - timestampMs) / 1000;
  if (diffSec < 0)
    return "Now";
  if (diffSec < 60)
    return "Now";
  if (diffSec < 3600)
    return std::to_string(diffSec / 60) + "m";
  if (diffSec < 86400)
    return std::to_string(diffSec / 3600) + "h";
  std::time_t tt = static_cast<std::time_t>(timestampMs / 1000);
  std::tm lt{};
  localtime_r(&tt, &lt);
  char buf[16];
  std::snprintf(buf, sizeof buf, "%02d/%02d", lt.tm_mday, lt.tm_mon + 1);
  return std::string(buf);
}

std::vector<NotifGroup> loadNotificationGroups(const std::string &path,
                                               int64_t nowWallMs,
                                               int maxAgeSec) {
  std::vector<NotifGroup> out;
  if (path.empty())
    return out;
  std::error_code ec;
  if (!fs::is_regular_file(path, ec))
    return out;

  // Cap reads so a corrupted/huge history file can never stall the render loop.
  constexpr size_t kMaxBytes = 512u * 1024u;
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return out;
  std::string text;
  text.reserve(std::min<size_t>(kMaxBytes, fs::file_size(path, ec)));
  char buf[8192];
  while (text.size() < kMaxBytes && f) {
    f.read(buf, std::min<size_t>(sizeof buf, kMaxBytes - text.size()));
    std::streamsize got = f.gcount();
    if (got <= 0)
      break;
    text.append(buf, static_cast<size_t>(got));
  }

  Json root;
  if (!parseJson(text, root) || root.type != Json::Arr)
    return out;

  const int64_t cutoff = nowWallMs - int64_t(maxAgeSec) * 1000;
  const int64_t futureGuard = nowWallMs + 60000;
  std::unordered_map<std::string, size_t> index;

  for (const auto &item : root.a) {
    if (item.type != Json::Obj)
      continue;
    const Json *t = item.find("time");
    if (!t || t->type != Json::Num)
      continue;
    int64_t ms = static_cast<int64_t>(t->n);
    if (ms < cutoff || ms > futureGuard)
      continue;
    // Deliberately ignore "summary", "body", "actions", "image":
    // lockscreen notifications are always redacted.
    const Json *an = item.find("appName");
    std::string app = (an && an->type == Json::Str && !an->s.empty()) ? an->s : "System";
    const Json *ai = item.find("appIcon");
    std::string icon = (ai && ai->type == Json::Str) ? ai->s : "";

    auto it = index.find(app);
    if (it == index.end()) {
      index.emplace(app, out.size());
      out.push_back(NotifGroup{std::move(app), std::move(icon), 1, ms, ""});
    } else {
      NotifGroup &g = out[it->second];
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

} // namespace llock
