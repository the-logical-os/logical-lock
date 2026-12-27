#include <clocale>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "app.h"

int main(int argc, char **argv) {
  bool selfCheck = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
      std::puts("logical-lock - Material 3 Expressive session locker\n"
                "usage: logical-lock [--check|--dry-run] [--help] [--version]\n"
                "Config: ~/.config/logical/lock.json (edit via logical-settings)\n"
                "Exit codes: 0 unlocked / check passed, 1 lock refused / missing protocol / PAM "
                "unavailable, 2 EGL/GLES3 unavailable (screen was NOT locked)");
      return 0;
    }
    if (!std::strcmp(argv[i], "--version")) {
      std::puts("logical-lock 1.0.0");
      return 0;
    }
    if (!std::strcmp(argv[i], "--check") || !std::strcmp(argv[i], "--dry-run")) {
      selfCheck = true;
    }
  }
  setvbuf(stderr, nullptr, _IONBF, 0);
  std::setlocale(LC_ALL, "");
  llock::App app;
  if (selfCheck)
    return app.runSelfCheck();
  std::fprintf(stderr, "logical-lock: starting (pid %d)\n", int(getpid()));
  int rc = app.run();
  std::fprintf(stderr, "logical-lock: exiting with code %d\n", rc);
  return rc;
}
