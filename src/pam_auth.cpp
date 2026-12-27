#include "pam_auth.h"

#include <pwd.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>

#ifndef LOGICAL_LOCK_DEV_STUB_PAM
#include <security/pam_appl.h>
#endif

namespace llock {

PamAuth::PamAuth() {
  efd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (passwd *pw = getpwuid(getuid()))
    user_ = pw->pw_name;
#ifdef LOGICAL_LOCK_DEV_STUB_PAM
  std::fprintf(stderr,
               "logical-lock: *** INSECURE DEV BUILD: PAM disabled, password is 'unlock' ***\n");
#endif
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
  if (efd_ >= 0)
    close(efd_);
}

bool PamAuth::busy() const {
  std::lock_guard<std::mutex> g(mu_);
  return pending_ || working_;
}

bool PamAuth::submit(const char *pw, size_t len) {
  std::lock_guard<std::mutex> g(mu_);
  if (pending_ || working_ || len >= kMaxPassword)
    return false;
  memcpy(buf_, pw, len);
  buf_[len] = '\0';
  len_ = len;
  pending_ = true;
  cv_.notify_one();
  return true;
}

bool PamAuth::poll(bool &success) {
  uint64_t v;
  while (read(efd_, &v, sizeof v) > 0) {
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
    if (quit_)
      return;
    pending_ = false;
    working_ = true;
    lk.unlock();
    bool ok = authenticate();
    lk.lock();
    explicit_bzero(buf_, sizeof buf_); // wipe immediately after verification
    len_ = 0;
    working_ = false;
    result_ = ok;
    haveResult_ = true;
    uint64_t one = 1;
    if (write(efd_, &one, sizeof one) < 0) {
    }
  }
}

#ifdef LOGICAL_LOCK_DEV_STUB_PAM

bool PamAuth::authenticate() {
  usleep(450 * 1000); // emulate PAM latency
  std::lock_guard<std::mutex> g(mu_);
  return std::string(buf_, len_) == "unlock";
}

#else

namespace {
struct ConvData {
  const char *pw;
};

int conversation(int n, const pam_message **msg, pam_response **resp, void *appdata) {
  auto *cd = static_cast<ConvData *>(appdata);
  auto *replies = static_cast<pam_response *>(calloc(size_t(n), sizeof(pam_response)));
  if (!replies)
    return PAM_BUF_ERR;
  for (int i = 0; i < n; ++i) {
    switch (msg[i]->msg_style) {
    case PAM_PROMPT_ECHO_OFF:
    case PAM_PROMPT_ECHO_ON:
      replies[i].resp = strdup(cd->pw);
      if (!replies[i].resp) {
        for (int j = 0; j < i; ++j)
          if (replies[j].resp) {
            explicit_bzero(replies[j].resp, strlen(replies[j].resp));
            free(replies[j].resp);
          }
        free(replies);
        return PAM_BUF_ERR;
      }
      break;
    default:
      break; // PAM_ERROR_MSG / PAM_TEXT_INFO ignored
    }
  }
  *resp = replies;
  return PAM_SUCCESS;
}
} // namespace

bool PamAuth::authenticate() {
  // Copy under the lock so submit() cannot race (buf_ is only rewritten when idle).
  char local[kMaxPassword];
  {
    std::lock_guard<std::mutex> g(mu_);
    memcpy(local, buf_, sizeof local);
  }
  ConvData cd{local};
  pam_conv conv{conversation, &cd};
  pam_handle_t *h = nullptr;
  bool ok = false;
  if (pam_start("logical-lock", user_.c_str(), &conv, &h) == PAM_SUCCESS) {
    int r = pam_authenticate(h, 0);
    if (r == PAM_SUCCESS)
      r = pam_acct_mgmt(h, 0);
    ok = r == PAM_SUCCESS;
    if (ok)
      pam_setcred(h, PAM_REFRESH_CRED);
    pam_end(h, r);
  }
  explicit_bzero(local, sizeof local);
  return ok;
}

#endif

} // namespace llock
