#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "../../activities/Activity.h"
#include "../ui/ToyboxScreen.h"
#include "AppWifiPolicy.h"
#include "XAppManifest.h"

struct M3Environment;
struct M3Runtime;
struct M3Module;
struct M3Function;

namespace linkplay {
class Radio;
class Session;
}  // namespace linkplay

namespace live::engine {
class RadioLease;
}  // namespace live::engine

// Hosts a sandboxed WebAssembly (.wasm) game or app loaded from the SD card.
class WasmAppActivity final : public Activity {
 public:
  WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest);
  ~WasmAppActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const xapp::Manifest& manifest);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

  bool preventAutoSleep() override { return (manifest_.permPreventSleep && preventSleep_) || linkActive_; }

  // Host state exposed to wasm3 C import trampolines via m3_GetUserData(runtime).
  GfxRenderer& gfx() { return renderer; }
  MappedInputManager& input() { return mappedInput; }
  const xapp::Manifest& manifest() const { return manifest_; }
  M3Module* module() const { return module_; }
  toybox::Interactions& interactions() { return interactions_; }

  void markCommitted() { committedInRender_ = true; }
  void requestLeave() { leaveRequested_ = true; }
  void requestRepaint() { requestUpdate(); }
  void setPreventSleep(const bool on) { preventSleep_ = on && manifest_.permPreventSleep; }

  // LinkPlay (ESP-NOW) lifecycle helpers invoked by host imports.
  int32_t linkStart(uint16_t gameId);
  int32_t linkUpdate();
  int32_t linkIsFirst() const;
  int32_t linkPeerName(char* out, int32_t cap) const;
  int32_t linkSend(const uint8_t* data, uint8_t len);
  int32_t linkRecv(uint8_t* out, uint8_t cap);
  int32_t linkSay(uint8_t note);
  int32_t linkTakeSay();
  void linkStop();

  // Built-in system keyboard modal helpers (launched outside RenderLock).
  int32_t requestKeyboard(const char* title, const char* initial, int32_t maxLen, int32_t inputType);
  int32_t pollKeyboard(char* out, int32_t cap);

  // System Wi-Fi selection modal helpers (launched outside RenderLock).
  int32_t requestWifiConnect();
  int32_t pollWifiConnect();

  // IMU accelerometer lifecycle helpers (auto-slept on app exit).
  int32_t setImuEnabled(bool on);
  int32_t readImuAccelMg(int32_t out3[3]) const;

  // Touch sample ring buffer consumer invoked by host_input_pop_touch_sample.
  bool popTouchSample(int32_t& x, int32_t& y, int32_t& flags);

  // True when Wi-Fi is up. On a pass with user input this first joins the saved
  // network, blocking until it is up or the join times out; the radio goes back
  // down when the app closes. Call with the RenderLock held.
  bool ensureWifi();

 private:
  // Touch sample ring buffer (populated outside RenderLock in loop()).
  struct TouchSample {
    int16_t x = 0;
    int16_t y = 0;
    uint8_t flags = 0;  // 1=down, 2=move, 4=up
  };
  static constexpr uint16_t kTouchRingCap = 256;
  void pushTouchSample(int16_t x, int16_t y, uint8_t flags);

  bool loadAndInitWasm();
  void releaseAppWifi();
  void teardownWasm();
  void setError(const char* stage, const char* detail);
  void renderErrorScreen();

  xapp::Manifest manifest_;
  uint8_t* wasmBytes_ = nullptr;
  size_t wasmSize_ = 0;

  M3Environment* env_ = nullptr;
  M3Runtime* runtime_ = nullptr;
  M3Module* module_ = nullptr;
  M3Function* fnInit_ = nullptr;
  M3Function* fnLoop_ = nullptr;
  M3Function* fnRender_ = nullptr;
  M3Function* fnOnExit_ = nullptr;

  bool running_ = false;
  bool committedInRender_ = false;
  bool leaveRequested_ = false;
  bool preventSleep_ = false;
  bool imuActive_ = false;
  bool linkActive_ = false;
  std::unique_ptr<linkplay::Radio> linkRadio_;
  std::unique_ptr<linkplay::Session> linkSession_;

  bool inAppLoop_ = false;
  xapp::WifiJoinPolicy wifiPolicy_;
  std::unique_ptr<live::engine::RadioLease> wifiLease_;
  bool wifiPendingOpen_ = false;
  bool wifiOpen_ = false;
  bool wifiOwnedByApp_ = false;
  int32_t wifiState_ = 0;  // 0=idle/pending, 1=connected, -1=cancelled/failed

  bool kbPendingOpen_ = false;
  bool kbOpen_ = false;
  int32_t kbState_ = 0;  // 0=idle/open, 1=confirmed, -1=cancelled
  std::string kbTitle_;
  std::string kbInitial_;
  std::string kbResult_;
  size_t kbMaxLen_ = 128;
  int32_t kbInputType_ = 0;

  std::string errorTitle_;
  std::string errorDetail_;

  TouchSample touchRing_[kTouchRingCap]{};
  std::atomic<uint16_t> touchHead_{0};
  std::atomic<uint16_t> touchTail_{0};
  bool usesTouchStream_ = false;
  bool touchWasDown_ = false;
  int16_t touchLastX_ = -1;
  int16_t touchLastY_ = -1;

  toybox::Interactions interactions_;
};
