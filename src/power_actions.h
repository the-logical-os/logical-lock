// Strict power-action policy gating and hardened execution (logind D-Bus + fixed execv fallback).
#pragma once

#include <string_view>

namespace llock {

inline bool isAllowedPowerAction(std::string_view action) {
  return action == "suspend" || action == "poweroff" || action == "reboot";
}

inline bool canExecutePowerAction(std::string_view action, bool requirePasswordToPower,
                                  bool showPower, bool authenticated) {
  if (!isAllowedPowerAction(action))
    return false;
  if (!authenticated && !showPower)
    return false;
  if (action == "poweroff" || action == "reboot")
    return !requirePasswordToPower || authenticated;
  // "suspend"
  return showPower || authenticated;
}

// Executes an allow-listed power action via org.freedesktop.login1 on the system
// bus, falling back to a detached double-fork execv with fixed absolute paths.
bool executePowerAction(const char *action);

} // namespace llock
