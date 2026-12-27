// Password verification on a worker thread; results delivered through an eventfd.
#pragma once
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace llock {

class PamAuth {
public:
  static constexpr size_t kMaxPassword = 256;

  PamAuth();
  ~PamAuth();
  PamAuth(const PamAuth &) = delete;
  PamAuth &operator=(const PamAuth &) = delete;

  // Must be called BEFORE taking ext_session_lock_manager_v1.lock.
  // Verifies user lookup, eventfd, and PAM service availability.
  bool checkAvailable(std::string &serviceUsed, std::string &err);

  int eventFd() const { return efd_; }
  const std::string &user() const { return user_; }
  bool busy() const;
  // Copies the password into the worker; caller must wipe its own buffer immediately.
  bool submit(const char *pw, size_t len);
  // Drains the eventfd; returns true if a result is available.
  bool poll(bool &success);

private:
  void run();
  bool authenticate();

  int efd_ = -1;
  std::thread th_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool quit_ = false, pending_ = false, working_ = false, haveResult_ = false, result_ = false;
  char buf_[kMaxPassword] = {};
  size_t len_ = 0;
  std::string user_;
  std::string serviceName_ = "logical-lock";
};

} // namespace llock
