#include "power_actions.h"

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace llock {

namespace {

const char *logindMethodFor(std::string_view action) {
  if (action == "suspend")
    return "Suspend";
  if (action == "poweroff")
    return "PowerOff";
  if (action == "reboot")
    return "Reboot";
  return nullptr;
}

bool callLogind(const char *method) {
  sd_bus *bus = nullptr;
  if (sd_bus_open_system(&bus) < 0 || !bus)
    return false;
  sd_bus_set_method_call_timeout(bus, 1000000ULL);
  sd_bus_error err = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = nullptr;
  int r = sd_bus_call_method(bus, "org.freedesktop.login1", "/org/freedesktop/login1",
                             "org.freedesktop.login1.Manager", method, &err, &reply, "b", 0);
  if (reply)
    sd_bus_message_unref(reply);
  sd_bus_error_free(&err);
  sd_bus_flush_close_unref(bus);
  return r >= 0;
}

void closeInheritedFds() {
#ifdef SYS_close_range
  if (syscall(SYS_close_range, 3u, ~0u, 0u) == 0)
    return;
#endif
  long maxFd = sysconf(_SC_OPEN_MAX);
  if (maxFd < 0 || maxFd > 65536)
    maxFd = 4096;
  for (int fd = 3; fd < int(maxFd); ++fd)
    close(fd);
}

bool spawnFixedExecv(const char *action) {
  pid_t pid = fork();
  if (pid < 0)
    return false;
  if (pid == 0) {
    pid_t grand = fork();
    if (grand < 0)
      _exit(127);
    if (grand > 0)
      _exit(0);
    setsid();
    int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO)
        close(devnull);
    }
    closeInheritedFds();
    const char *const argvSys[] = {"systemctl", action, nullptr};
    const char *const argvLog[] = {"loginctl", action, nullptr};
    execv("/usr/bin/systemctl", const_cast<char *const *>(argvSys));
    execv("/bin/systemctl", const_cast<char *const *>(argvSys));
    execv("/usr/bin/loginctl", const_cast<char *const *>(argvLog));
    execv("/bin/loginctl", const_cast<char *const *>(argvLog));
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

} // namespace

bool executePowerAction(const char *action) {
  if (!action || !isAllowedPowerAction(action))
    return false;
  if (const char *method = logindMethodFor(action); method && callLogind(method))
    return true;
  return spawnFixedExecv(action);
}

} // namespace llock
