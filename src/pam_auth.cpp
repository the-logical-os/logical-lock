#include "pam_auth.h"

#include <pwd.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#ifndef LOGICAL_LOCK_DEV_STUB_PAM
#include <security/pam_appl.h>
#endif

namespace fs = std::filesystem;

namespace llock {

namespace {
bool serviceFileExists(const char *name) {
  std::error_code ec;
  const std::string p1 = std::string("/etc/pam.d/") + name;
  const std::string p2 = std::string("/usr/lib/pam.d/") + name;
  return (fs::is_regular_file(p1, ec) && access(p1.c_str(), R_OK) == 0) ||
         (fs::is_regular_file(p2, ec) && access(p2.c_str(), R_OK) == 0);
}
} // namespace

PamAuth::PamAuth() {
  efd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (passwd *pw = getpwuid(getuid()); pw && pw->pw_name && *pw->pw_name)
    user_ = pw->pw_name;
#ifdef LOGICAL_LOCK_DEV_STUB_PAM
  std::fprintf(stderr,
               "logical-lock: *** INSECURE DEV BUILD: PAM disabled, password is 'unlock' ***\n");
#endif
  if (efd_ >= 0)
    th_ = std::thread([this] { run(); });
}

PamAuth::~PamAuth() {
  {
    std::lock_guard<std::mutex> g(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  if (th_.joinable())
    th_.join();
  explicit_bzero(buf_, sizeof buf_);
  if (efd_ >= 0) {
    close(efd_);
    efd_ = -1;
  }
}

bool PamAuth::checkAvailable(std::string &serviceUsed, std::string &err) {
  if (efd_ < 0) {
    err = "eventfd creation failed for PAM worker";
    return false;
  }
  if (user_.empty()) {
    err = "cannot resolve current username via getpwuid(getuid())";
    return false;
  }
#ifdef LOGICAL_LOCK_DEV_STUB_PAM
  serviceUsed = "dev-stub";
  return true;
#else
  const char *candidates[] = {"logical-lock", "system-auth", "login"};
  const char *chosen = nullptr;
  for (const char *cand : candidates) {
    if (serviceFileExists(cand)) {
      chosen = cand;
      break;
    }
  }
  if (!chosen) {
    err = "no readable PAM service file found (checked logical-lock, system-auth, login)";
    return false;
  }
  pam_conv dummyConv{nullptr, nullptr};
  pam_handle_t *h = nullptr;
  int r = pam_start(chosen, user_.c_str(), &dummyConv, &h);
  if (r != PAM_SUCCESS || !h) {
    err = std::string("pam_start('") + chosen + "') failed: " +
          (h ? pam_strerror(h, r) : "unknown error");
    if (h)
      pam_end(h, r);
    return false;
  }
  pam_end(h, PAM_SUCCESS);
  {
    std::lock_guard<std::mutex> g(mu_);
    serviceName_ = chosen;
  }
  serviceUsed = chosen;
  return true;
#endif
}

bool PamAuth::busy() const {
  std::lock_guard<std::mutex> g(mu_);
  return pending_ || working_;
}

bool PamAuth::submit(const char *pw, size_t len) {
  if (!pw || len == 0 || len >= kMaxPassword || efd_ < 0)
    return false;
  std::lock_guard<std::mutex> g(mu_);
  if (pending_ || working_ || haveResult_ || quit_)
    return false;
  memcpy(buf_, pw, len);
  buf_[len] = '\0';
  len_ = len;
  pending_ = true;
  cv_.notify_one();
  return true;
}

bool PamAuth::poll(bool &success) {
  if (efd_ >= 0) {
    uint64_t v = 0;
    while (read(efd_, &v, sizeof v) > 0) {
    }
  }
  std::lock_guard<std::mutex> g(mu_);
  if (!haveResult_)
    return false;
  haveResult_ = false;
  success = result_;
  return true;
}

void PamAuth::run() {
  std::unique_lock<std::mutex> lk(mu_);
  while (true) {
    cv_.wait(lk, [this] { return pending_ || quit_; });
    if (quit_) {
      explicit_bzero(buf_, sizeof buf_);
      len_ = 0;
      return;
    }
    pending_ = false;
    working_ = true;
    lk.unlock();
    bool ok = authenticate();
    lk.lock();
    explicit_bzero(buf_, sizeof buf_);
    len_ = 0;
    working_ = false;
    result_ = ok;
    haveResult_ = true;
    uint64_t one = 1;
    if (efd_ >= 0 && write(efd_, &one, sizeof one) < 0) {
    }
  }
}

#ifdef LOGICAL_LOCK_DEV_STUB_PAM

bool PamAuth::authenticate() {
  usleep(450 * 1000);
  std::lock_guard<std::mutex> g(mu_);
  return len_ == 6 && memcmp(buf_, "unlock", 6) == 0;
}

#else

namespace {
struct ConvData {
  const char *pw;
};

int conversation(int n, const pam_message **msg, pam_response **resp, void *appdata) {
  if (n <= 0 || n > 64 || !msg || !resp || !appdata)
    return PAM_CONV_ERR;
  auto *cd = static_cast<ConvData *>(appdata);
  auto *replies = static_cast<pam_response *>(calloc(size_t(n), sizeof(pam_response)));
  if (!replies)
    return PAM_BUF_ERR;
  auto freeReplies = [&](int count) {
    for (int j = 0; j < count; ++j) {
      if (replies[j].resp) {
        explicit_bzero(replies[j].resp, strlen(replies[j].resp));
        free(replies[j].resp);
      }
    }
    free(replies);
  };
  if (!cd->pw) {
    freeReplies(0);
    return PAM_CONV_ERR;
  }
  for (int i = 0; i < n; ++i) {
    if (!msg[i])
      continue;
    switch (msg[i]->msg_style) {
    case PAM_PROMPT_ECHO_OFF:
      replies[i].resp = strdup(cd->pw);
      if (!replies[i].resp) {
        freeReplies(i);
        return PAM_BUF_ERR;
      }
      break;
    case PAM_PROMPT_ECHO_ON:
      // Never disclose password material to an echoing prompt.
      freeReplies(i);
      return PAM_CONV_ERR;
    default:
      break;
    }
  }
  *resp = replies;
  return PAM_SUCCESS;
}
} // namespace

bool PamAuth::authenticate() {
  char local[kMaxPassword] = {};
  std::string service;
  {
    std::lock_guard<std::mutex> g(mu_);
    memcpy(local, buf_, sizeof local);
    local[kMaxPassword - 1] = '\0';
    explicit_bzero(buf_, sizeof buf_);
    len_ = 0;
    service = serviceName_;
  }
  ConvData cd{local};
  pam_conv conv{conversation, &cd};
  pam_handle_t *h = nullptr;
  bool ok = false;
  int r = pam_start(service.c_str(), user_.c_str(), &conv, &h);
  if (r == PAM_SUCCESS && h) {
    r = pam_authenticate(h, 0);
    if (r == PAM_SUCCESS)
      r = pam_acct_mgmt(h, 0);
    ok = (r == PAM_SUCCESS);
    if (ok)
      pam_setcred(h, PAM_REFRESH_CRED);
    else
      std::fprintf(stderr, "logical-lock: PAM auth failed (service=%s): %s\n", service.c_str(),
                   pam_strerror(h, r));
    pam_end(h, r);
  } else {
    std::fprintf(stderr, "logical-lock: pam_start failed (service=%s): %d\n", service.c_str(), r);
    if (h)
      pam_end(h, r);
  }
  explicit_bzero(local, sizeof local);
  return ok;
}

#endif

} // namespace llock
