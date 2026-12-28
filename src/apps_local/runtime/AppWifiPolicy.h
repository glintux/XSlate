#pragma once

#include <cstdint>

namespace xapp {

// After a failed join, how long an app's network checks answer "offline" at
// once. Apps with an offline fallback check on every tap, and each join can
// block for seconds.
constexpr uint32_t kWifiRetryAfterMs = 30000;

// When an installed app's net_is_connected() may bring Wi-Fi up.
class WifiJoinPolicy {
 public:
  // userInput: this app_loop() pass carries a button or touch, so somebody
  // asked for something. Apps also check from app_init(), app_render() and idle
  // passes to pick a label, and those must not start the radio.
  bool mayJoin(const bool userInput, const bool linkActive, const uint32_t nowMs) const {
    if (!userInput || linkActive) return false;
    return !failed_ || nowMs - failedAtMs_ >= kWifiRetryAfterMs;
  }

  void joinFinished(const bool connected, const uint32_t nowMs) {
    failed_ = !connected;
    failedAtMs_ = nowMs;
  }

 private:
  bool failed_ = false;
  uint32_t failedAtMs_ = 0;
};

}  // namespace xapp
