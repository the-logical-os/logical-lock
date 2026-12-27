// Redacted lockscreen notification model.
// Reads local notification history JSON without touching org.freedesktop.Notifications
// on D-Bus. Private message content is never retained: only sanitized app name,
// monogram fallback, icon spec, timestamp, and per-app count.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace llock {

struct NotifGroup {
  std::string app;      // sanitized display app name (never a message body)
  std::string monogram; // deterministic 1-glyph fallback when icon is absent
  std::string icon;     // app_icon / desktop-entry spec for icon lookup
  int count = 0;
  int64_t latestMs = 0; // wall-clock milliseconds
  std::string ageLabel; // "Now", "2m", "1h", "12/27"
};

// Validates UTF-8, replaces control chars and invalid bytes safely, trims, and
// caps length at a UTF-8 codepoint boundary.
std::string sanitizeUtf8SingleLine(std::string_view in, size_t maxBytes = 128);

// Extracts a deterministic 1-character uppercase ASCII or first valid UTF-8
// codepoint monogram (fallback "?" if empty).
std::string extractMonogram(std::string_view utf8);

// Checks ~/.local/state/logical/notifications.json, ~/.cache/logical/notifications.json,
// then ~/.cache/notifications/notifications.json (no quickshell paths).
std::string defaultNotificationStatePath();

// Overflow-safe relative age formatter for lockscreen display.
std::string relativeAgeLabel(int64_t timestampMs, int64_t nowWallMs);

// Parses history JSON and returns app-grouped, recent, sorted redacted entries.
std::vector<NotifGroup> loadNotificationGroups(const std::string &path, int64_t nowWallMs,
                                               int maxAgeSec);

// Adapter encapsulating the notification source for logical-lock.
class NotificationSource {
public:
  explicit NotificationSource(std::string path = "") : path_(std::move(path)) {}
  void setPath(std::string path) { path_ = std::move(path); }
  const std::string &path() const { return path_; }
  std::vector<NotifGroup> load(int64_t nowWallMs, int maxAgeSec) const;

private:
  std::string path_;
};

} // namespace llock
