#pragma once

#include <cstdint>

// Protects an existing unreadable progress file from being overwritten by the
// fallback opening page (e.g. spine 0, page 0) until the reader moves to a
// different position or explicitly recovers a remote position.
class ProgressFallbackGuard {
 public:
  void protectFallback(const uint32_t positionKey) {
    active_ = true;
    fallbackKey_ = positionKey;
  }

  bool preservesFallback(const uint32_t positionKey) const { return active_ && fallbackKey_ == positionKey; }

  bool hasUnreadableProgress() const { return active_; }

  void clear() { active_ = false; }

 private:
  bool active_ = false;
  uint32_t fallbackKey_ = 0;
};
