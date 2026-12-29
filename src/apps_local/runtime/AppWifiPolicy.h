#pragma once

#include <cstdint>

namespace xapp {

// After a failed join, how long an app's network checks answer "offline" at
// once. Apps with an offline fallback check on every tap, and each join can
// block for seconds.
constexpr uint32_t kWifiRetryAfterMs = 30000;

// How long a recent button/touch input arms a deferred app_loop() Wi-Fi join
// (covers an e-ink repaint between a tap and the next state-machine tick, e.g.
// Wordle's Step::Connecting).
constexpr uint32_t kWifiInputWindowMs = 3000;

// When an installed app's net_is_connected() may bring Wi-Fi up.
class WifiJoinPolicy {
 public:
  // Call when a real button or touch event arrives in app_loop().
  void noteInput(const uint32_t nowMs) {
    inputArmed_ = true;
    inputAtMs_ = nowMs;
  }

  void consumeInput() { inputArmed_ = false; }

  // inLoop: true only while inside app_loop() (never app_init() or app_render(),
  // where apps check connectivity merely to pick a label).
  bool mayJoin(const bool inLoop, const bool linkActive, const uint32_t nowMs) const {
    if (!inLoop || linkActive) return false;
    if (!inputArmed_ || nowMs - inputAtMs_ > kWifiInputWindowMs) return false;
    return !failed_ || nowMs - failedAtMs_ >= kWifiRetryAfterMs;
  }

  void joinFinished(const bool connected, const uint32_t nowMs) {
    inputArmed_ = false;
    failed_ = !connected;
    failedAtMs_ = nowMs;
  }

 private:
  bool inputArmed_ = false;
  uint32_t inputAtMs_ = 0;
  bool failed_ = false;
  uint32_t failedAtMs_ = 0;
};

}  // namespace xapp
