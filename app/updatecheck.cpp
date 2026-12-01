#include "updatecheck.h"
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace cz {

static std::vector<long> parts(const std::string& v) {
  std::vector<long> o;
  size_t i = 0;
  if (i < v.size() && (v[i] == 'v' || v[i] == 'V')) i++;
  long cur = 0; bool any = false;
  for (; i <= v.size(); i++) {
    char c = i < v.size() ? v[i] : '\0';
    if (c >= '0' && c <= '9') { if (cur < 100000000) cur = cur * 10 + (c - '0'); any = true; }
    else if (c == '.') { o.push_back(any ? cur : 0); cur = 0; any = false; }
    else { if (any || o.empty()) o.push_back(cur); break; }   // '-', '+', '~', end, or anything else stops the number
  }
  return o;
}

int compareVersions(const std::string& a, const std::string& b) {
  auto x = parts(a), y = parts(b);
  size_t n = std::max(x.size(), y.size());
  for (size_t i = 0; i < n; i++) {
    long p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
    if (p != q) return p < q ? -1 : 1;
  }
  return 0;
}

bool latestFromIndex(const std::string& text, const std::string& package, std::string& version) {
  bool found = false;
  size_t pos = 0;
  while (pos <= text.size()) {                       // stanzas are separated by blank lines
    size_t end = text.find("\n\n", pos);
    std::string st = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    pos = end == std::string::npos ? text.size() + 1 : end + 2;
    std::string pkg, ver;
    size_t l = 0;
    while (l < st.size()) {
      size_t e = st.find('\n', l);
      std::string line = st.substr(l, e == std::string::npos ? std::string::npos : e - l);
      l = e == std::string::npos ? st.size() : e + 1;
      while (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.compare(0, 9, "Package: ") == 0) pkg = line.substr(9);
      else if (line.compare(0, 9, "Version: ") == 0) ver = line.substr(9);
    }
    if (pkg == package && !ver.empty() && ver.size() <= 40) {
      if (!found || compareVersions(ver, version) > 0) { version = ver; found = true; }
    }
  }
  return found;
}

bool validUpdateUrl(const std::string& url) {
  if (url.size() < 12 || url.size() > 300 || url.compare(0, 8, "https://") != 0) return false;
  for (char c : url) if (c <= ' ' || c > '~' || c == '\'' || c == '"' || c == '`' || c == '\\') return false;
  return true;
}

void UpdateCheck::finish(State s, const std::string& err) {
  if (pid_ > 0) { kill(pid_, SIGKILL); waitpid(pid_, nullptr, 0); pid_ = -1; }
  if (fd_ >= 0) { close(fd_); fd_ = -1; }
  state_ = s; err_ = err;
  body_.clear(); body_.shrink_to_fit();
}

void UpdateCheck::abort() { if (state_ == State::Checking) finish(State::Idle, ""); else state_ = State::Idle; }

bool UpdateCheck::start(const std::string& url, const std::string& package, uint32_t nowMs) {
  if (state_ == State::Checking || !validUpdateUrl(url)) return false;
  int p[2];
  if (pipe(p) != 0) { err_ = "no pipe"; state_ = State::Failed; return false; }
  pid_t pid = fork();
  if (pid < 0) { close(p[0]); close(p[1]); err_ = "cannot start"; state_ = State::Failed; return false; }
  if (pid == 0) {                                    // child: curl writes the page to the pipe; nothing else is inherited
    dup2(p[1], 1);
    int dn = open("/dev/null", O_RDWR);
    if (dn >= 0) { dup2(dn, 0); dup2(dn, 2); }
    for (int fd = 3; fd < 256; fd++) close(fd);
    execlp(curl_.c_str(), curl_.c_str(), "-sSfL", "--proto", "=https", "--max-redirs", "3", "--max-time", "20",
           "--max-filesize", "4194304", "-A", "civ-zero-update-check", "--", url.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  close(p[1]);
  fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
  fd_ = p[0]; pid_ = pid; package_ = package; body_.clear(); latest_.clear(); err_.clear();
  startedMs_ = nowMs; state_ = State::Checking;
  return true;
}

UpdateCheck::State UpdateCheck::poll(uint32_t nowMs) {
  if (state_ != State::Checking) return state_;
  char buf[4096];
  for (;;) {
    ssize_t n = read(fd_, buf, sizeof buf);
    if (n > 0) {
      body_.append(buf, static_cast<size_t>(n));
      if (body_.size() > kUpdateMaxBytes) { finish(State::Failed, "list too big"); return state_; }
      continue;
    }
    if (n == 0) {                                    // curl closed the pipe: it is finished
      int st = 0;
      waitpid(pid_, &st, 0); pid_ = -1;
      bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
      if (!ok) { finish(State::Failed, WIFEXITED(st) && WEXITSTATUS(st) == 127 ? "curl is not installed" : "no connection"); return state_; }
      std::string v;
      if (!latestFromIndex(body_, package_, v)) { finish(State::Failed, "app not in the store list"); return state_; }
      std::string keep = v;
      finish(State::Done, "");
      latest_ = keep;
      return state_;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
    if (errno == EINTR) continue;
    finish(State::Failed, "read error"); return state_;
  }
  if (nowMs - startedMs_ > kUpdateTimeoutMs) finish(State::Failed, "timed out");
  return state_;
}

}  // namespace cz
