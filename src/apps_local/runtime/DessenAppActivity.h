#pragma once

#include <freeink/DessenFreeInk.h>
#include <sdk/dessen_abi.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "../../activities/Activity.h"
#include "../ui/ToyboxScreen.h"
#include "AppWifiPolicy.h"
#include "XAppManifest.h"

namespace linkplay {
class Radio;
class Session;
}  // namespace linkplay

namespace live::engine {
class RadioLease;
}  // namespace live::engine

// Hosts a sandboxed Extended-Dessen (RV32IMC) game or app loaded from the SD card.
class DessenAppActivity final : public Activity {
 public:
  DessenAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest);
  ~DessenAppActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const xapp::Manifest& manifest);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

  bool preventAutoSleep() override { return (manifest_.permPreventSleep && preventSleep_) || linkActive_; }
  bool skipLoopDelay() override {
    return running_ && !needsDisplay_.load(std::memory_order_relaxed) &&
           (host_.state() == dessen::State::Running || hasPendingTouch());
  }

  GfxRenderer& gfx() { return renderer; }
  const xapp::Manifest& manifest() const { return manifest_; }
  const std::string& appDir() const { return appDir_; }
  toybox::Interactions& interactions() { return interactions_; }

  void setPreventSleep(const bool on) { preventSleep_ = on && manifest_.permPreventSleep; }
  void setBackButtonRect(const freeink::ui::Rect& rect) { backButtonRect_ = rect; }
  bool ensureWifi();
  int startWifiConnect();
  int pollAsyncOp();

  // Touch sample ring buffer consumer invoked by HostServices::xsTouchPop.
  bool hasPendingTouch() const;
  bool popTouchSample(int16_t& x, int16_t& y, uint16_t& flags);

  // IMU accelerometer lifecycle helpers (auto-slept on app exit).
  bool ensureImuEnabled();
  bool readImuAccelMg(int32_t out3[3]) const;

  // Built-in system keyboard modal helper (launched outside RenderLock).
  int startTextInput(const char* prompt, const char* initial, char* out, uint32_t cap, uint8_t inputType);
  int pollTextInput();

  // LinkPlay (ESP-NOW) lifecycle helpers invoked by HostServices.
  int linkStart(uint16_t gameId);
  int linkUpdate();
  int linkIsFirst() const;
  int linkPeerName(char* out, uint32_t cap) const;
  int linkSend(const uint8_t* data, uint32_t len);
  int linkRecv(uint8_t* out, uint32_t cap);
  int linkSay(uint8_t note);
  int linkTakeSay();
  void linkStop();

  // Headless resumable worker VM lifecycle helpers (mutually exclusive with Wi-Fi and LinkPlay).
  struct WorkerState;
  int workerOpen(const std::string& sdPath, uint32_t memKb);
  int workerSend(const uint8_t* data, uint32_t len);
  int workerStep(uint32_t budget, uint8_t* resp, uint32_t cap);
  int workerClose();

 private:
  class HostServices;

  struct TouchSample {
    int16_t x = 0;
    int16_t y = 0;
    uint16_t flags = 0;  // 1=down, 2=move, 4=up
  };
  struct PendingInput {
    bool valid = false;
    freeink::ui::InputSnapshot snap{};
    dessen::FreeInkHost::Swipe swipe = dessen::FreeInkHost::SwipeNone;
    bool sideways = false;
    bool held = false;
  };
  static constexpr uint16_t kTouchRingCap = 256;

  void pushTouchSample(int16_t x, int16_t y, uint16_t flags);
  bool loadAndInitDessen();
  void releaseAppWifi();
  void teardownDessen();
  void setError(const char* stage, const char* detail);
  void renderErrorScreen();
  void drainInitialFrame();

  xapp::Manifest manifest_;
  std::string appDir_;
  uint8_t* guestMem_ = nullptr;
  size_t guestMemCap_ = 0;

  std::unique_ptr<HostServices> services_;
  dessen::FreeInkHost host_;

  bool running_ = false;
  bool preventSleep_ = false;
  bool imuActive_ = false;
  bool linkActive_ = false;
  std::unique_ptr<linkplay::Radio> linkRadio_;
  std::unique_ptr<linkplay::Session> linkSession_;
  std::unique_ptr<WorkerState> worker_;

  bool inAppLoop_ = false;
  xapp::WifiJoinPolicy wifiPolicy_;
  std::unique_ptr<live::engine::RadioLease> wifiLease_;
  bool wifiPendingOpen_ = false;
  bool wifiOpen_ = false;
  bool wifiOwnedByApp_ = false;
  int32_t wifiState_ = 0;  // 0=idle/pending, 1=connected, -1=cancelled/failed

  std::atomic<bool> needsDisplay_{false};
  uint8_t pendingRefreshMode_ = DSN_REFRESH_DEFAULT;
  PendingInput pendingInput_{};
  freeink::ui::Rect backButtonRect_{};
  int16_t safeInsetLeft_ = 0;
  int16_t safeInsetTop_ = 0;

  bool kbPendingOpen_ = false;
  bool kbOpen_ = false;
  int32_t kbState_ = 0;  // 0=idle/open, 1=confirmed, -1=cancelled
  char* kbOut_ = nullptr;
  uint32_t kbOutCap_ = 0;
  std::string kbTitle_;
  std::string kbInitial_;
  std::string kbResult_;
  size_t kbMaxLen_ = 128;
  uint8_t kbInputType_ = DSN_XS_KB_TEXT;

  std::string errorTitle_;
  std::string errorDetail_;

  TouchSample touchRing_[kTouchRingCap]{};
  std::atomic<uint16_t> touchHead_{0};
  std::atomic<uint16_t> touchTail_{0};
  bool touchWasDown_ = false;
  int16_t touchLastX_ = -1;
  int16_t touchLastY_ = -1;

  toybox::Interactions interactions_;
};
