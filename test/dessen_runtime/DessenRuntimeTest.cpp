#include <freeink/DessenFreeInk.h>
#include <freeink/DessenServices.h>
#include <gtest/gtest.h>
#include <sdk/dessen_abi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "apps_local/runtime/XAppManifest.h"
#include "network/TrustedRootCAs.h"

namespace {

using namespace freeink::ui;

struct RecordingTarget final : DrawTarget {
  std::vector<std::string> ops;
  Rect clip{0, 0, 32767, 32767};

  Size measureText(FontId, const char* text, TextStyle) const override {
    return Size{static_cast<int16_t>(text ? 8 * std::strlen(text) : 0), 16};
  }
  int16_t lineHeight(FontId) const override { return 16; }
  Rect clipRect() const override { return clip; }
  bool setClipRect(Rect r) override {
    clip = r;
    ops.push_back("clip " + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" +
                  std::to_string(r.height));
    return true;
  }
  void fill(Rect r, Paint p, uint8_t = 0, uint8_t = 0) override {
    ops.push_back("fill " + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" +
                  std::to_string(r.height) + " c" + std::to_string(static_cast<int>(p.color)));
  }
  void stroke(Rect, Paint, uint8_t, uint8_t = 0, uint8_t = 0) override {}
  void line(Point, Point, uint8_t, Paint) override {}
  void triangle(Point, Point, Point, Paint) override {}
  void text(Rect r, const char* s, TextStyle) override {
    ops.push_back("text " + std::to_string(r.x) + "," + std::to_string(r.y) + " " + (s ? s : ""));
  }
  void bitmap(Rect, BitmapRef, BitmapMode, Paint, Rotation = Rotation::None) override {}
};

struct MockServices final : dessen::Services {
  struct Touch {
    int16_t x;
    int16_t y;
    uint16_t flags;
  };
  uint32_t nowMs = 1000;
  std::deque<Touch> touches;
  std::map<std::string, std::string> files;
  std::string lastLog;
  std::string lastSleepAgenda;
  bool lastPreventSleep = false;
  std::string lastKbPrompt;
  std::string lastKbInitial;
  uint8_t lastKbType = 0;
  char* kbOut = nullptr;
  uint32_t kbCap = 0;
  int kbCountdown = 0;
  bool linkActive = false;
  uint16_t linkGameId = 0;
  std::vector<uint8_t> linkSent;
  std::vector<uint8_t> linkIncoming;
  int linkSay = -1;
  int linkIncomingSay = -1;

  uint32_t millisNow() override { return nowMs; }
  bool xsHasTouchSample() override { return !touches.empty(); }
  int xsTouchPop(int16_t* x, int16_t* y, uint16_t* flags) override {
    if (touches.empty()) return 0;
    const Touch t = touches.front();
    touches.pop_front();
    if (x) *x = t.x;
    if (y) *y = t.y;
    if (flags) *flags = t.flags;
    return 1;
  }
  int fsWrite(const char* path, const uint8_t* data, uint32_t len) override {
    files[path] = std::string(reinterpret_cast<const char*>(data), len);
    return 0;
  }
  int xsFsSize(const char* path) override {
    const auto it = files.find(path);
    return it == files.end() ? DSN_ERR_IO : static_cast<int>(it->second.size());
  }
  int xsHeaderBand(DrawTarget& target, const DeviceContext& device, const char* title) override {
    target.fill(Rect{0, 0, device.width, 76}, Paint::solid(Color::Black));
    TextStyle st;
    st.font = DSN_FONT_TITLE;
    st.inverted = true;
    target.text(Rect{16, 0, static_cast<int16_t>(device.width - 32), 76}, title ? title : "", st);
    return 0;
  }
  int xsDrawText(DrawTarget& target, uint8_t, int16_t x, int16_t y, int16_t h, const char* s, uint8_t) override {
    target.text(Rect{x, y, 480, h > 16 ? h : static_cast<int16_t>(16)}, s ? s : "", TextStyle{});
    return 0;
  }
  int xsMeasureText(uint8_t, const char* s) override { return s ? static_cast<int>(std::strlen(s) * 8) : 0; }
  int xsUiMetric(uint8_t, uint8_t metric) override {
    switch (metric) {
      case DSN_XS_METRIC_LINE_HEIGHT:
        return 21;
      case DSN_XS_METRIC_CHROME_HEIGHT:
        return 83;
      case DSN_XS_METRIC_BODY_TOP:
        return 119;
      case DSN_XS_METRIC_MARGIN:
        return 16;
      case DSN_XS_METRIC_GUTTER:
        return 12;
      default:
        return 0;
    }
  }
  int xsPreventSleep(bool on) override {
    lastPreventSleep = on;
    return 0;
  }
  void xsLog(const char* msg) override { lastLog = msg ? msg : ""; }
  int xsHasPlugin(const char* id) override { return (id && std::strcmp(id, "daybook-web") == 0) ? 1 : 0; }
  int xsSetSleepAgenda(const char* text, uint32_t len) override {
    lastSleepAgenda.assign(text ? text : "", len);
    return 1;
  }
  int xsTextInputStart(const char* prompt, const char* initial, char* out, uint32_t cap, uint8_t inputType) override {
    lastKbPrompt = prompt ? prompt : "";
    lastKbInitial = initial ? initial : "";
    lastKbType = inputType;
    kbOut = out;
    kbCap = cap;
    kbCountdown = 2;
    return dessen::kPending;
  }
  int poll() override {
    if (kbCountdown <= 0) return DSN_ERR_IO;
    if (--kbCountdown > 0) return dessen::kPending;
    static constexpr char kReply[] = "Hello";
    const size_t n = std::strlen(kReply);
    if (n + 1 > kbCap) return DSN_ERR_TOO_BIG;
    std::memcpy(kbOut, kReply, n + 1);
    return static_cast<int>(n);
  }
  int xsLinkStart(uint16_t gameId) override {
    linkActive = true;
    linkGameId = gameId;
    return 1;
  }
  int xsLinkUpdate() override { return linkActive ? 1 : 0; }
  int xsLinkIsFirst() override { return linkActive ? 1 : 0; }
  int xsLinkPeerName(char* out, uint32_t cap) override {
    static constexpr char kPeer[] = "Peer";
    if (!linkActive || cap <= 4) return 0;
    std::memcpy(out, kPeer, 5);
    return 4;
  }
  int xsLinkSend(const uint8_t* data, uint32_t len) override {
    if (!linkActive || len > 192) return 0;
    linkSent.assign(data, data + len);
    return 1;
  }
  int xsLinkRecv(uint8_t* out, uint32_t cap) override {
    if (!linkActive || linkIncoming.empty() || cap == 0) return 0;
    const size_t n = std::min<size_t>(linkIncoming.size(), cap);
    std::memcpy(out, linkIncoming.data(), n);
    linkIncoming.clear();
    return static_cast<int>(n);
  }
  int xsLinkSay(uint8_t note) override {
    if (!linkActive) return 0;
    linkSay = note;
    return 1;
  }
  int xsLinkTakeSay() override {
    if (!linkActive) return -1;
    const int v = linkIncomingSay;
    linkIncomingSay = -1;
    return v;
  }
  void xsLinkStop() override { linkActive = false; }
  int wifiReleases = 0;
  int xsWifiRelease() override {
    ++wifiReleases;
    return 0;
  }
};

std::vector<uint8_t> readFixture() {
  FILE* f = std::fopen(DESSEN_TEST_FIXTURE_PATH, "rb");
  EXPECT_NE(f, nullptr) << "Missing fixture: " << DESSEN_TEST_FIXTURE_PATH;
  if (!f) return {};
  std::vector<uint8_t> data;
  uint8_t buf[512];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
  std::fclose(f);
  return data;
}

TEST(XAppManifestTest, ParseWasmAndDessenDefaultsAndExtensions) {
  xapp::Manifest m;
  const char* wasmJson =
      R"({"id":"go","name":"Go","category":"game","memory_kb":512,"permissions":["storage","nearby"]})";
  ASSERT_TRUE(xapp::parseManifestJson(wasmJson, std::strlen(wasmJson), m));
  EXPECT_EQ(m.runtime, xapp::Runtime::Wasm);
  EXPECT_FALSE(m.isDessen());
  EXPECT_EQ(m.entry, "app.wasm");
  EXPECT_EQ(m.memoryKb, 512u);
  EXPECT_TRUE(m.permStorage);
  EXPECT_TRUE(m.permNearby);

  const char* explicitDessen = R"({"id":"go","name":"Go","runtime":"dessen","memory_kb":1024})";
  ASSERT_TRUE(xapp::parseManifestJson(explicitDessen, std::strlen(explicitDessen), m));
  EXPECT_EQ(m.runtime, xapp::Runtime::Dessen);
  EXPECT_TRUE(m.isDessen());
  EXPECT_EQ(m.entry, "app.dvm");
  EXPECT_EQ(m.memoryKb, 1024u);

  for (const char* entryName : {"custom.dvm", "game.ds", "prog.bin"}) {
    std::string j = std::string(R"({"id":"demo","entry":")") + entryName + R"("})";
    ASSERT_TRUE(xapp::parseManifestJson(j.c_str(), j.size(), m));
    EXPECT_TRUE(m.isDessen()) << entryName;
    EXPECT_EQ(m.entry, entryName);
  }

  const char* pluginJson = R"({"id":"daybook-web","category":"plugin"})";
  ASSERT_TRUE(xapp::parseManifestJson(pluginJson, std::strlen(pluginJson), m));
  EXPECT_EQ(m.category, xapp::Category::Plugin);
  EXPECT_EQ(m.entry, "plugin.js");
  EXPECT_FALSE(m.isDessen());

  const char* clampLow = R"({"id":"tiny","memory_kb":16})";
  ASSERT_TRUE(xapp::parseManifestJson(clampLow, std::strlen(clampLow), m));
  EXPECT_EQ(m.memoryKb, 64u);

  const char* clampHigh = R"({"id":"huge","memory_kb":9999})";
  ASSERT_TRUE(xapp::parseManifestJson(clampHigh, std::strlen(clampHigh), m));
  EXPECT_EQ(m.memoryKb, 4096u);
  EXPECT_FALSE(m.requiresPsram);

  const char* psramJson = R"({"id":"chess-study","runtime":"dessen","memory_kb":512,"requires":["psram"]})";
  ASSERT_TRUE(xapp::parseManifestJson(psramJson, std::strlen(psramJson), m));
  EXPECT_TRUE(m.isDessen());
  EXPECT_EQ(m.memoryKb, 512u);
  EXPECT_TRUE(m.requiresPsram);

  const char* badId = R"({"id":"../escape"})";
  EXPECT_FALSE(xapp::parseManifestJson(badId, std::strlen(badId), m));

  const char* badEntry = R"({"id":"ok","entry":"../app.dvm"})";
  EXPECT_FALSE(xapp::parseManifestJson(badEntry, std::strlen(badEntry), m));
}

TEST(XAppManifestTest, LoadManifestProbesDessenFallbacks) {
  Storage.reset();
  const std::string dir = "/.crosspoint/apps/games/testgame";
  Storage.files[dir + "/manifest.json"] = R"({"id":"testgame","name":"Test"})";

  xapp::Manifest m;
  EXPECT_FALSE(xapp::loadManifest(dir, m));

  Storage.files[dir + "/app.bin"] = "bin";
  ASSERT_TRUE(xapp::loadManifest(dir, m));
  EXPECT_TRUE(m.isDessen());
  EXPECT_EQ(m.entry, "app.bin");
  EXPECT_EQ(m.wasmPath, dir + "/app.bin");

  Storage.files[dir + "/app.dvm"] = "dvm";
  ASSERT_TRUE(xapp::loadManifest(dir, m));
  EXPECT_TRUE(m.isDessen());
  EXPECT_EQ(m.entry, "app.dvm");
  EXPECT_EQ(m.wasmPath, dir + "/app.dvm");

  Storage.files[dir + "/app.wasm"] = "wasm";
  ASSERT_TRUE(xapp::loadManifest(dir, m));
  EXPECT_FALSE(m.isDessen());
  EXPECT_EQ(m.entry, "app.wasm");
}

TEST(DessenVmTest, RejectsBadImagesAndTrapsOutOfBounds) {
  alignas(4) uint8_t mem[64 * 1024]{};
  dessen::FreeInkHost host;

  // Invalid magic
  EXPECT_FALSE(host.load(mem, 16, sizeof(mem)));
  // Truncated image
  EXPECT_FALSE(host.load(mem, 4, sizeof(mem)));

  // Valid header with RV32IM instruction lw t0, 0(x0) replaced by OOB store to 0x10000000.
  const uint32_t header[4] = {DSN_MAGIC, sizeof(mem), 16, DSN_API_VERSION};
  // lui t0, 0x10000 (0x100002b7); sw x0, 0(t0) (0x0002a023)
  const uint32_t code[2] = {0x100002b7u, 0x0002a023u};
  std::memcpy(mem, header, sizeof(header));
  std::memcpy(mem + 16, code, sizeof(code));
  ASSERT_TRUE(host.load(mem, 24, sizeof(mem)));

  RecordingTarget target;
  DeviceContext dev;
  dev.width = 480;
  dev.height = 800;
  EXPECT_EQ(host.step(target, dev, InputSnapshot{}), dessen::State::Faulted);
  EXPECT_EQ(host.vm().fault_addr, 0x10000000u);
}

TEST(DessenVmTest, RunsAllXSlateExtensionSyscalls) {
  const auto image = readFixture();
  ASSERT_FALSE(image.empty());

  alignas(4) uint8_t mem[64 * 1024]{};
  ASSERT_LE(image.size(), sizeof(mem));
  std::memcpy(mem, image.data(), image.size());

  MockServices svc;
  svc.touches.push_back({12, 34, DSN_XS_TOUCH_DOWN});
  svc.linkIncoming = {'O', 'K'};
  svc.linkIncomingSay = 9;

  dessen::FreeInkHost host;
  host.setServices(&svc);
  ASSERT_TRUE(host.load(mem, static_cast<uint32_t>(image.size()), sizeof(mem)));
  EXPECT_EQ(host.takeRefreshMode(), DSN_REFRESH_DEFAULT);

  DeviceContext screen;
  screen.width = 480;
  screen.height = 800;
  screen.safeArea = Insets{10, 0, 0, 0};
  RecordingTarget target;
  InputSnapshot none;

  std::vector<uint8_t> modes;
  int timedWaits = 0;
  int kbPolls = 0;
  for (int iter = 0; iter < 32; ++iter) {
    const dessen::State st = host.step(target, screen, none);
    if (host.takeRefreshRequest()) modes.push_back(host.takeRefreshMode());
    if (st == dessen::State::Waiting) {
      if (++timedWaits == 1) {
        const auto saved = svc.touches.front();
        svc.touches.pop_front();
        svc.nowMs = 1100;
        EXPECT_EQ(host.step(target, screen, none), dessen::State::Waiting);
        svc.touches.push_front(saved);
      }
      continue;
    }
    if (st == dessen::State::Busy) {
      ++kbPolls;
      continue;
    }
    if (st == dessen::State::Exited || st == dessen::State::Faulted) break;
  }

  ASSERT_EQ(host.state(), dessen::State::Exited);
  EXPECT_EQ(host.exitCode(), 0);
  EXPECT_EQ(modes, (std::vector<uint8_t>{DSN_REFRESH_FAST, DSN_REFRESH_HALF, DSN_REFRESH_FULL}));
  EXPECT_EQ(host.takeRefreshMode(), DSN_REFRESH_DEFAULT);
  EXPECT_GE(timedWaits, 1);
  EXPECT_GE(kbPolls, 1);
  EXPECT_TRUE(svc.lastPreventSleep);
  EXPECT_EQ(svc.lastLog, "xs-ok");
  EXPECT_EQ(svc.lastSleepAgenda.size(), 250u);
  EXPECT_EQ(svc.lastKbPrompt, "Title");
  EXPECT_EQ(svc.lastKbInitial, "Init");
  EXPECT_EQ(svc.lastKbType, DSN_XS_KB_URL);
  EXPECT_EQ(svc.linkGameId, 0x0A02);
  EXPECT_EQ(svc.linkSent, (std::vector<uint8_t>{'M', 'O', 'V', 'E'}));
  EXPECT_EQ(svc.linkSay, 7);
  EXPECT_FALSE(svc.linkActive);
  EXPECT_EQ(svc.wifiReleases, 1);

  bool sawHeaderFill = false;
  bool sawRestoredClip = false;
  bool sawTextInPanelCoords = false;
  for (const auto& op : target.ops) {
    if (op == "fill 0,0 480x76 c4") sawHeaderFill = true;
    if (op == "clip 0,10 480x790") sawRestoredClip = true;
    if (op == "text 10,110 Hi") sawTextInPanelCoords = true;
  }
  EXPECT_TRUE(sawHeaderFill);
  EXPECT_TRUE(sawRestoredClip);
  EXPECT_TRUE(sawTextInPanelCoords);
}

TEST(TrustedRootCAsTest, MatchesPinnedHttpsHostsOnly) {
  EXPECT_EQ(netca::trustedCaForUrl("https://lichess.org/api/account"), netca::kTrustedRootCAs);
  EXPECT_EQ(netca::trustedCaForUrl("HTTPS://LICHESS.ORG:443/api/account/playing"), netca::kTrustedRootCAs);
  EXPECT_EQ(netca::trustedCaForUrl("https://github.com/glintux/XSlate-Apps/releases"), netca::kTrustedRootCAs);
  EXPECT_EQ(netca::trustedCaForUrl("https://raw.githubusercontent.com/glintux/XSlate-Apps/main/catalog.json"),
            netca::kTrustedRootCAs);
  EXPECT_EQ(netca::trustedCaForUrl("https://objects.githubusercontent.com/abc"), netca::kTrustedRootCAs);
  EXPECT_EQ(netca::trustedCaForUrl("https://release-assets.githubusercontent.com/abc"), netca::kTrustedRootCAs);

  EXPECT_EQ(netca::trustedCaForUrl("http://lichess.org/api/account"), nullptr);
  EXPECT_EQ(netca::trustedCaForUrl("https://evil-lichess.org/api/account"), nullptr);
  EXPECT_EQ(netca::trustedCaForUrl("https://lichess.org.evil.com/api/account"), nullptr);
  EXPECT_EQ(netca::trustedCaForUrl("https://example.com/"), nullptr);
  EXPECT_EQ(netca::trustedCaForUrl("https://calibre.local:8080/opds"), nullptr);
}

TEST(DessenVmTest, WorkerSyscallsValidateArguments) {
  alignas(4) uint8_t mem[64 * 1024]{};
  // Call xs_worker_open("/app/w.dvm", 0) -> expect -1 (DSN_ERR_INVALID)
  // Store "/app/w.dvm" at guest addr 0x200 (512).
  const uint32_t header[4] = {DSN_MAGIC, sizeof(mem), 16, DSN_API_VERSION};
  // 16: li a7, 185 (0x0b900893); li a0, 512 (0x20000513); li a1, 10 (0x00a00593); li a2, 0 (0x00000613); ecall (0x00000073)
  // 36: li a7, 0 (0x00000893); ecall (0x00000073)  -- exit with a0 = worker_open return
  const uint32_t code[7] = {
      0x0b900893u,  // addi a7, x0, 185 (xs_worker_open)
      0x20000513u,  // addi a0, x0, 512
      0x00a00593u,  // addi a1, x0, 10
      0x00000613u,  // addi a2, x0, 0 (mem_kb = 0 -> invalid)
      0x00000073u,  // ecall
      0x00000893u,  // addi a7, x0, 0 (exit)
      0x00000073u,  // ecall
  };
  std::memcpy(mem, header, sizeof(header));
  std::memcpy(mem + 16, code, sizeof(code));
  std::memcpy(mem + 512, "/app/w.dvm", 10);

  MockServices svc;
  dessen::FreeInkHost host;
  host.setServices(&svc);
  ASSERT_TRUE(host.load(mem, 1024, sizeof(mem)));

  RecordingTarget target;
  DeviceContext dev;
  dev.width = 480;
  dev.height = 800;
  EXPECT_EQ(host.step(target, dev, InputSnapshot{}), dessen::State::Exited);
  EXPECT_EQ(host.exitCode(), DSN_ERR_INVALID);
}

}  // namespace
