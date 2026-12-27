// Redacted lockscreen notification model.
// Reads the logical-notifications daemon's history JSON without touching
// org.freedesktop.Notifications on D-Bus. Private message content is never
// retained: only app name, icon spec, timestamp and per-app count.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace llock {

struct NotifGroup {
  std::string app;       // display app name (never a message body)
  std::string icon;      // app_icon / desktop-entry spec for icon lookup
  int count = 0;
  int64_t latestMs = 0;  // wall-clock milliseconds
  std::string ageLabel;  // "Now", "2m", "1h", "12/27"
};

// Mirrors lnotif::NotificationStore::defaultHistoryFilePath().
std::string defaultNotificationStatePath();

// Formats a relative age for lockscreen display.
std::string relativeAgeLabel(int64_t timestampMs, int64_t nowWallMs);

// Parses the daemon's history JSON and returns app-grouped, recent, sorted
// redacted entries. Entries older than maxAgeSec are discarded.
std::vector<NotifGroup> loadNotificationGroups(const std::string &path,
                                               int64_t nowWallMs,
                                               int maxAgeSec);

} // namespace llock
