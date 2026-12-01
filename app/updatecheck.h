// "Is there a newer version in the store?" Read-only: downloads the store's public package list, finds this app's
// newest version and compares. Nothing is sent about the player, nothing is installed. The download is done by the
// system's curl, started without a shell, polled from the main loop (no threads), with a time and size limit.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <sys/types.h>

namespace cz {

// Compare dotted versions ("1.0.1" > "1.0.0" > "0.9"). Leading 'v' and anything after '-', '+' or '~' is ignored.
// Returns <0, 0, >0. Non-numeric parts count as 0.
int compareVersions(const std::string& a, const std::string& b);

// Reads an apt "Packages" index and returns the highest Version of `package` (false if it is not listed).
bool latestFromIndex(const std::string& text, const std::string& package, std::string& version);

// Only https:// addresses of plain visible characters are accepted.
bool validUpdateUrl(const std::string& url);

constexpr size_t kUpdateMaxBytes = 4u << 20;     // stop after 4 MB
constexpr uint32_t kUpdateTimeoutMs = 25000;

class UpdateCheck {
 public:
  explicit UpdateCheck(std::string curlPath = "curl") : curl_(std::move(curlPath)) {}
  ~UpdateCheck() { abort(); }
  UpdateCheck(const UpdateCheck&) = delete;
  UpdateCheck& operator=(const UpdateCheck&) = delete;
  enum class State { Idle, Checking, Done, Failed };
  bool start(const std::string& url, const std::string& package, uint32_t nowMs);   // false if busy / bad url / cannot run curl
  State poll(uint32_t nowMs);                    // call often while Checking
  State state() const { return state_; }
  const std::string& latest() const { return latest_; }    // valid when Done
  const std::string& error() const { return err_; }        // valid when Failed
  void abort();                                  // stop a running check; also returns Done / Failed to Idle (read the result first)
 private:
  void finish(State s, const std::string& err);
  std::string curl_, package_, body_, latest_, err_;
  pid_t pid_ = -1;
  int fd_ = -1;
  uint32_t startedMs_ = 0;
  State state_ = State::Idle;
};

}  // namespace cz
