#include <clocale>
#include <cstdio>
#include <cstring>

#include "app.h"

int main(int argc, char **argv) {
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
      std::puts("logical-lock - Material 3 Expressive session locker\n"
                "usage: logical-lock [--help] [--version]\n"
                "Config: ~/.config/logical/lock.json (edit via logical-settings)\n"
                "Exit codes: 0 unlocked, 1 lock refused / no compositor support, "
                "2 EGL/GLES3 unavailable (screen was NOT locked)");
      return 0;
    }
    if (!std::strcmp(argv[i], "--version")) {
      std::puts("logical-lock 1.0.0");
      return 0;
    }
  }
  std::setlocale(LC_ALL, "");
  llock::App app;
  return app.run();
}
