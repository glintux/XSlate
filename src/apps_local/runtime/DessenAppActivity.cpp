#include "DessenAppActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <freeink/DessenServices.h>

#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

#include "../../DevMode.h"
#include "../../HapticFeedback.h"
#include "../../activities/network/WifiSelectionActivity.h"
#include "../../activities/util/KeyboardEntryActivity.h"
#include "../../components/UITheme.h"
#include "../../components/UiAppHelpers.h"
#include "../../network/HttpDownloader.h"
#include "../Shelf.h"
#include "../link/LinkRadio.h"
#include "../link/LinkSession.h"
#include "../live/LiveEngine.h"
#include "../player/PlayerName.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxSeed.h"
#include "../ui/ToyboxTheme.h"

namespace {

namespace fui = freeink::ui;
constexpr char kLogTag[] = "DESSEN";
constexpr size_t kMinGuestMemBytes = 64u * 1024u;
#ifdef BOARD_HAS_PSRAM
constexpr size_t kMaxGuestMemBytes = 4u * 1024u * 1024u;
#else
constexpr size_t kMaxGuestMemBytes = 2u * 1024u * 1024u;
#endif
constexpr size_t kMaxWorkerMemBytes = 4u * 1024u * 1024u;
constexpr size_t kWorkerStdinCap = 4096u;
constexpr size_t kWorkerStdoutCap = 8192u;
constexpr size_t kGuestHeadroomBytes = 64u * 1024u;
constexpr size_t kMaxAppDataFileBytes = 512u * 1024u;
constexpr size_t kMaxHttpResponseBytes = 32u * 1024u;
constexpr uint32_t kStepBudget = 200000u;
constexpr int kMaxLoopSlices = 8;
constexpr int kMaxInitSlices = 32;
constexpr unsigned long kLongPressThresholdMs = 550ul;

int fontIdFromCode(const uint8_t code) {
  switch (code) {
    case DSN_XS_FONT_TILE:
      return toybox::kTileFontId;
    case DSN_XS_FONT_UI:
      return toybox::kUiFontId;
    case DSN_XS_FONT_LARGE:
      return toybox::kLargeFontId;
    case DSN_XS_FONT_HUGE:
      return toybox::kHugeFontId;
    default:
      return toybox::kTileFontId;
  }
}

int fontCutMetric(const uint8_t code, const uint8_t metric) {
  const auto& cut = (code == DSN_XS_FONT_UI)      ? toybox::kUiCut
                    : (code == DSN_XS_FONT_LARGE) ? toybox::kLargeCut
                    : (code == DSN_XS_FONT_HUGE)  ? toybox::kHugeCut
                                                  : toybox::kTileCut;
  switch (metric) {
    case DSN_XS_METRIC_LINE_HEIGHT:
      return cut.lineHeight;
    case DSN_XS_METRIC_INK_HEIGHT:
    case DSN_XS_METRIC_CAP_HEIGHT:
      return cut.inkHeight;
    default:
      return 0;
  }
}

bool hasSafeRelativeComponents(const char* rel) {
  if (!rel) return false;
  if (rel[0] == '\0') return true;
  if (std::strchr(rel, '\\') != nullptr) return false;
  const char* seg = rel;
  for (const char* p = rel;; ++p) {
    if (*p == '/' || *p == '\0') {
      const size_t n = static_cast<size_t>(p - seg);
      if (n == 0 && *p != '\0') return false;
      if (n == 1 && seg[0] == '.') return false;
      if (n == 2 && seg[0] == '.' && seg[1] == '.') return false;
      if (*p == '\0') break;
      seg = p + 1;
    }
  }
  return true;
}

bool parseDessenRequest(const char* req, const uint32_t reqLen, std::string& methodOut, std::string& urlOut,
                        std::vector<HttpDownloader::Header>& headersOut) {
  if (!req || reqLen < 4) return false;
  const char* end = req + reqLen;
  const char* mEnd = static_cast<const char*>(std::memchr(req, '\0', reqLen));
  if (!mEnd || mEnd + 1 >= end) return false;
  methodOut.assign(req, static_cast<size_t>(mEnd - req));

  const char* url = mEnd + 1;
  const char* uEnd = static_cast<const char*>(std::memchr(url, '\0', static_cast<size_t>(end - url)));
  if (!uEnd) return false;
  urlOut.assign(url, static_cast<size_t>(uEnd - url));
  if (urlOut.rfind("https://", 0) != 0 && urlOut.rfind("http://", 0) != 0) return false;

  headersOut.clear();
  const char* cur = uEnd + 1;
  while (cur < end && *cur != '\0') {
    const char* nEnd = static_cast<const char*>(std::memchr(cur, '\0', static_cast<size_t>(end - cur)));
    if (!nEnd || nEnd + 1 >= end) return false;
    const char* val = nEnd + 1;
    const char* vEnd = static_cast<const char*>(std::memchr(val, '\0', static_cast<size_t>(end - val)));
    if (!vEnd) return false;
    headersOut.push_back(HttpDownloader::Header{std::string(cur, static_cast<size_t>(nEnd - cur)),
                                                std::string(val, static_cast<size_t>(vEnd - val))});
    cur = vEnd + 1;
  }
  return true;
}

int giveBytes(const void* src, const size_t len, uint8_t* dst, const uint32_t cap) {
  if (len > cap) return DSN_ERR_TOO_BIG;
  if (len > 0) std::memcpy(dst, src, len);
  return static_cast<int>(len);
}

std::string sanitizeAgendaId(std::string id) {
  for (char& c : id) {
    const bool ok =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
    if (!ok) c = '_';
  }
  if (id.empty() || id[0] == '.') id.insert(0, "app");
  return id;
}

bool getLocalTm(struct tm& out) {
  if (halClock.localTime(out)) return true;
  const time_t now = std::time(nullptr);
  if (now > 1600000000) {
    localtime_r(&now, &out);
    return true;
  }
  return false;
}

uint32_t allocAlignedGuestMemSize(const size_t fileSize, const uint32_t manifestMemKb) {
  const size_t desired = std::max<size_t>(static_cast<size_t>(manifestMemKb) * 1024u, fileSize + kGuestHeadroomBytes);
  return static_cast<uint32_t>(std::clamp<size_t>(desired, kMinGuestMemBytes, kMaxGuestMemBytes));
}

}  // namespace

class DessenAppActivity::HostServices final : public dessen::Services {
 public:
  explicit HostServices(DessenAppActivity& owner) : owner_(owner) {}

  uint32_t timeNow() override {
    struct tm t{};
    if (halClock.localTime(t)) return static_cast<uint32_t>(std::mktime(&t));
    return static_cast<uint32_t>(std::time(nullptr));
  }

  int clock(uint8_t* out) override {
    struct tm t{};
    if (!getLocalTm(t)) return DSN_ERR_UNAVAILABLE;
    const uint16_t year = static_cast<uint16_t>(t.tm_year + 1900);
    out[0] = static_cast<uint8_t>(year & 0xFFu);
    out[1] = static_cast<uint8_t>((year >> 8) & 0xFFu);
    out[2] = static_cast<uint8_t>(t.tm_mon + 1);
    out[3] = static_cast<uint8_t>(t.tm_mday);
    out[4] = static_cast<uint8_t>(t.tm_hour);
    out[5] = static_cast<uint8_t>(t.tm_min);
    out[6] = static_cast<uint8_t>(t.tm_sec);
    out[7] = static_cast<uint8_t>(t.tm_wday);
    return 0;
  }

  bool randomBytes(uint8_t* out, const uint32_t n) override {
    uint32_t s = toybox::seed();
    for (uint32_t i = 0; i < n; ++i) {
      s ^= s << 13;
      s ^= s >> 17;
      s ^= s << 5;
      out[i] = static_cast<uint8_t>(s & 0xFFu);
    }
    return true;
  }

  int locale(char* out, const uint32_t cap) override {
    static constexpr char kEn[] = "en";
    return giveBytes(kEn, sizeof(kEn) - 1, reinterpret_cast<uint8_t*>(out), cap);
  }

  int backButton(const fui::Rect& rect) override {
    owner_.setBackButtonRect(rect);
    return 0;
  }

  int fsAppDir(char* out, const uint32_t cap) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    const std::string& dir = owner_.appDir();
    Storage.mkdir(dir.c_str(), true);
    if (dir.size() + 1 > cap) return DSN_ERR_TOO_BIG;
    std::memcpy(out, dir.c_str(), dir.size() + 1);
    return static_cast<int>(dir.size());
  }

  int fsRead(const char* path, uint8_t* out, const uint32_t cap) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    if (cap == 0 || cap > kMaxAppDataFileBytes) return DSN_ERR_TOO_BIG;
    HalFile f;
    if (!Storage.openFileForRead(kLogTag, sdPath.c_str(), f)) return DSN_ERR_IO;
    const size_t sz = f.size();
    if (sz > cap) return DSN_ERR_TOO_BIG;
    const size_t n = sz > 0 ? f.read(out, sz) : 0;
    return n == sz ? static_cast<int>(n) : DSN_ERR_IO;
  }

  int fsReadAt(const char* path, const uint32_t offset, uint8_t* out, const uint32_t cap) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    HalFile f;
    if (!Storage.openFileForRead(kLogTag, sdPath.c_str(), f)) return DSN_ERR_IO;
    if (offset >= f.size()) return 0;
    if (!f.seek(offset)) return DSN_ERR_IO;
    return static_cast<int>(f.read(out, cap));
  }

  int fsWrite(const char* path, const uint8_t* data, const uint32_t len) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    if (len > kMaxAppDataFileBytes) return DSN_ERR_TOO_BIG;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    Storage.mkdir(owner_.appDir().c_str(), true);
    const std::string tmpPath = sdPath + ".tmp";
    Storage.remove(tmpPath.c_str());
    HalFile f;
    if (!Storage.openFileForWrite(kLogTag, tmpPath.c_str(), f)) return DSN_ERR_IO;
    const size_t written = len > 0 ? f.write(data, len) : 0;
    f.close();
    if (written != len) {
      Storage.remove(tmpPath.c_str());
      return DSN_ERR_IO;
    }
    Storage.remove(sdPath.c_str());
    return Storage.rename(tmpPath.c_str(), sdPath.c_str()) ? 0 : DSN_ERR_IO;
  }

  int fsList(const char* path, char* out, const uint32_t cap) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath, true)) return DSN_ERR_DENIED;
    HalFile dir = Storage.open(sdPath.c_str());
    if (!dir || !dir.isDirectory()) return DSN_ERR_IO;
    std::string entries;
    while (true) {
      HalFile entry = dir.openNextFile();
      if (!entry) break;
      char nameBuf[128] = {};
      entry.getName(nameBuf, sizeof(nameBuf));
      if (nameBuf[0] != '\0' && std::strcmp(nameBuf, ".") != 0 && std::strcmp(nameBuf, "..") != 0) {
        entries += nameBuf;
        if (entry.isDirectory()) entries += '/';
        entries += '\n';
        if (entries.size() > cap) return DSN_ERR_TOO_BIG;
      }
    }
    return giveBytes(entries.data(), entries.size(), reinterpret_cast<uint8_t*>(out), cap);
  }

  int fsDelete(const char* path) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    return Storage.remove(sdPath.c_str()) ? 0 : DSN_ERR_IO;
  }

  int backlightSet(const int level, const int warmth) override {
    if (!Frontlight.present()) return DSN_ERR_UNAVAILABLE;
    const uint8_t pct = static_cast<uint8_t>(std::clamp(level, 0, 100));
    Frontlight.setOn(pct > 0);
    if (pct > 0) Frontlight.setBrightness(pct);
    if (warmth >= 0 && Frontlight.hasColorTemperature()) {
      Frontlight.setWarmth(static_cast<uint8_t>(std::clamp(warmth, 0, 100)));
    }
    return 0;
  }

  int backlightGet() override {
    if (!Frontlight.present()) return DSN_ERR_UNAVAILABLE;
    return Frontlight.isOn() ? static_cast<int>(Frontlight.brightness()) : 0;
  }

  int haptic(const int ms, const int strength) override {
    (void)strength;
    haptic_feedback::touchAction(ms >= 60);
    return 0;
  }

  int accel(uint8_t* out) override {
    if (!owner_.ensureImuEnabled()) return DSN_ERR_UNAVAILABLE;
    int32_t mg[3] = {0, 0, 0};
    if (!owner_.readImuAccelMg(mg)) return DSN_ERR_UNAVAILABLE;
    for (int i = 0; i < 3; ++i) {
      const int16_t v = static_cast<int16_t>(std::clamp<int32_t>(mg[i], -32768, 32767));
      out[i * 2] = static_cast<uint8_t>(static_cast<uint16_t>(v) & 0xFFu);
      out[i * 2 + 1] = static_cast<uint8_t>((static_cast<uint16_t>(v) >> 8) & 0xFFu);
    }
    return 6;
  }

  int wifiConnectStart() override {
    if (!owner_.manifest().permNetwork) return DSN_ERR_DENIED;
    return owner_.startWifiConnect();
  }

  int netStart(const char* req, const uint32_t reqLen, const uint8_t* body, const uint32_t bodyLen, uint8_t* resp,
               const uint32_t respCap) override {
    if (!owner_.manifest().permNetwork) return DSN_ERR_DENIED;
    if (WiFi.status() != WL_CONNECTED) return DSN_ERR_IO;
    if (respCap < 4) return DSN_ERR_TOO_BIG;

    std::string method;
    std::string url;
    std::vector<HttpDownloader::Header> headers;
    if (!parseDessenRequest(req, reqLen, method, url, headers)) return DSN_ERR_INVALID;
    if (method != "GET" && method != "POST" && method != "PUT") return DSN_ERR_UNAVAILABLE;
    if (!HttpDownloader::hasHeapFloor(url)) return DSN_ERR_IO;

    const size_t maxBytes = std::min<size_t>(respCap - 4, kMaxHttpResponseBytes);
    size_t received = 0;
    int status = 0;
    HttpDownloader::FetchOptions opts;
    opts.headers = std::move(headers);
    opts.statusOut = &status;
    opts.captureErrorBody = true;
    const auto sink = [resp, maxBytes, &received](const uint8_t* data, const size_t len) -> bool {
      if (!data || len == 0) return true;
      const size_t take = std::min(maxBytes - received, len);
      if (take > 0) {
        std::memcpy(resp + 4 + received, data, take);
        received += take;
      }
      return received < maxBytes;
    };
    const bool ok = (method == "GET") ? HttpDownloader::fetchUrl(url, sink, opts)
                                      : HttpDownloader::sendRequest(method, url, body, bodyLen, sink, opts);
    if (status == 0 && !ok && received == 0) return DSN_ERR_IO;
    if (status == 0) status = HttpDownloader::lastStatus();
    resp[0] = static_cast<uint8_t>((status >> 8) & 0xFF);
    resp[1] = static_cast<uint8_t>(status & 0xFF);
    resp[2] = 0;
    resp[3] = 0;
    return static_cast<int>(received);
  }

  int fetchStart(const char* req, const uint32_t reqLen, const char* dest) override {
    if (!owner_.manifest().permNetwork || !owner_.manifest().permStorage) return DSN_ERR_DENIED;
    if (WiFi.status() != WL_CONNECTED) return DSN_ERR_IO;
    std::string method;
    std::string url;
    std::vector<HttpDownloader::Header> headers;
    if (!parseDessenRequest(req, reqLen, method, url, headers)) return DSN_ERR_INVALID;
    if (method != "GET") return DSN_ERR_UNAVAILABLE;
    std::string sdDest;
    if (!resolveAppPath(dest, sdDest)) return DSN_ERR_DENIED;
    if (!HttpDownloader::hasHeapFloor(url)) return DSN_ERR_IO;

    Storage.mkdir(owner_.appDir().c_str(), true);
    const auto err = HttpDownloader::downloadToFile(url, sdDest, nullptr, nullptr, "", "", headers);
    if (err != HttpDownloader::OK) {
      const int st = HttpDownloader::lastStatus();
      Storage.remove(sdDest.c_str());
      return (st == 401 || st == 403) ? DSN_ERR_DENIED : DSN_ERR_IO;
    }
    HalFile f;
    if (!Storage.openFileForRead(kLogTag, sdDest.c_str(), f)) return 1;
    const size_t sz = f.size();
    return sz > 0 ? static_cast<int>(sz) : 1;
  }

  int textInputStart(const char* prompt, char* out, const uint32_t cap) override {
    return owner_.startTextInput(prompt, "", out, cap, DSN_XS_KB_TEXT);
  }

  int poll() override { return owner_.pollAsyncOp(); }

  uint32_t millisNow() override { return static_cast<uint32_t>(millis()); }
  bool xsHasTouchSample() override { return owner_.hasPendingTouch(); }

  int xsTouchPop(int16_t* x, int16_t* y, uint16_t* flags) override {
    int16_t px = 0;
    int16_t py = 0;
    uint16_t fl = 0;
    if (!owner_.popTouchSample(px, py, fl)) return 0;
    if (x) *x = px;
    if (y) *y = py;
    if (flags) *flags = fl;
    return 1;
  }

  int xsHeaderBand(fui::DrawTarget&, const fui::DeviceContext&, const char* title) override {
    fui::GfxRendererTarget target = toybox::makeTarget(owner_.gfx());
    const fui::InputSnapshot noInput{};
    toybox::Frame frame(target, target.deviceContext(), noInput, owner_.interactions());
    toybox::Screen screen(frame);
    fui::HeaderProps header;
    header.title = title ? title : "";
    header.borderEdges = fui::EdgesNone;
    toybox::headerBand(screen, header);
    return 0;
  }

  int xsDrawText(fui::DrawTarget&, const uint8_t font, const int16_t x, const int16_t y, const int16_t h, const char* s,
                 const uint8_t flags) override {
    if (!s) return DSN_ERR_INVALID;
    const int fid = fontIdFromCode(font);
    const bool black = (flags & 1u) != 0;
    if (h > 0) {
      toybox::drawCapsCentered(owner_.gfx(), fid, x, y, h, s, black);
    } else {
      owner_.gfx().drawText(fid, x, y, s, black);
    }
    return 0;
  }

  int xsMeasureText(const uint8_t font, const char* s) override {
    if (!s) return 0;
    return static_cast<int>(owner_.gfx().getTextWidth(fontIdFromCode(font), s));
  }

  int xsUiMetric(const uint8_t font, const uint8_t metric) override {
    switch (metric) {
      case DSN_XS_METRIC_LINE_HEIGHT:
      case DSN_XS_METRIC_INK_HEIGHT:
      case DSN_XS_METRIC_CAP_HEIGHT:
        return fontCutMetric(font, metric);
      case DSN_XS_METRIC_CHROME_HEIGHT:
        return toybox::kChromeHeight;
      case DSN_XS_METRIC_BODY_TOP:
        return toybox::kBodyTop;
      case DSN_XS_METRIC_MARGIN:
        return toybox::kMargin;
      case DSN_XS_METRIC_GUTTER:
        return toybox::kGutter;
      default:
        return 0;
    }
  }

  int xsPreventSleep(const bool on) override {
    owner_.setPreventSleep(on);
    return 0;
  }

  void xsLog(const char* msg) override { LOG_INF(kLogTag, "[%s] %s", owner_.manifest().id.c_str(), msg ? msg : ""); }

  int xsHasPlugin(const char* pluginId) override { return xapp::isPluginInstalled(pluginId ? pluginId : "") ? 1 : 0; }

  int xsSetSleepAgenda(const char* text, const uint32_t len) override {
    if (!owner_.manifest().permStorage) return 0;
    const std::string id = sanitizeAgendaId(owner_.manifest().id);
    Storage.mkdir("/.crosspoint/sleep-agenda", true);
    const std::string agendaPath = "/.crosspoint/sleep-agenda/" + id + ".txt";
    if (len == 0) {
      Storage.remove(agendaPath.c_str());
      return 1;
    }
    const uint32_t writeLen = std::min<uint32_t>(len, DSN_XS_SLEEP_AGENDA_MAX);
    HalFile f;
    if (!Storage.openFileForWrite(kLogTag, agendaPath.c_str(), f)) return 0;
    const size_t written = f.write(reinterpret_cast<const uint8_t*>(text), writeLen);
    f.close();
    if (written == writeLen && id == "daybook") {
      Storage.remove("/.crosspoint/sleep-agenda.txt");
    }
    return written == writeLen ? 1 : 0;
  }

  int xsFsSize(const char* path) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    HalFile f;
    if (!Storage.openFileForRead(kLogTag, sdPath.c_str(), f)) return DSN_ERR_IO;
    return static_cast<int>(f.size());
  }

  int xsTextInputStart(const char* prompt, const char* initial, char* out, const uint32_t cap,
                       const uint8_t inputType) override {
    return owner_.startTextInput(prompt, initial, out, cap, inputType);
  }

  int xsLinkStart(const uint16_t gameId) override {
    return owner_.manifest().permNearby ? owner_.linkStart(gameId) : 0;
  }
  int xsLinkUpdate() override { return owner_.manifest().permNearby ? owner_.linkUpdate() : 0; }
  int xsLinkIsFirst() override { return owner_.linkIsFirst(); }
  int xsLinkPeerName(char* out, const uint32_t cap) override { return owner_.linkPeerName(out, cap); }
  int xsLinkSend(const uint8_t* data, const uint32_t len) override {
    return owner_.manifest().permNearby ? owner_.linkSend(data, len) : 0;
  }
  int xsLinkRecv(uint8_t* out, const uint32_t cap) override {
    return owner_.manifest().permNearby ? owner_.linkRecv(out, cap) : 0;
  }
  int xsLinkSay(const uint8_t note) override { return owner_.manifest().permNearby ? owner_.linkSay(note) : 0; }
  int xsLinkTakeSay() override { return owner_.manifest().permNearby ? owner_.linkTakeSay() : -1; }
  void xsLinkStop() override { owner_.linkStop(); }

  int xsWifiRelease() override {
    owner_.releaseAppWifi();
    return 0;
  }

  int xsWorkerOpen(const char* path, const uint32_t memKb) override {
    if (!owner_.manifest().permStorage) return DSN_ERR_DENIED;
    std::string sdPath;
    if (!resolveAppPath(path, sdPath)) return DSN_ERR_DENIED;
    return owner_.workerOpen(sdPath, memKb);
  }

  int xsWorkerSend(const uint8_t* data, const uint32_t len) override { return owner_.workerSend(data, len); }

  int xsWorkerStep(const uint32_t budget, uint8_t* resp, const uint32_t cap) override {
    return owner_.workerStep(budget, resp, cap);
  }

  int xsWorkerClose() override { return owner_.workerClose(); }

 private:
  bool resolveAppPath(const char* guestPath, std::string& outSdPath, const bool allowDirRoot = false) const {
    if (!guestPath || guestPath[0] != '/') return false;
    const std::string& appDir = owner_.appDir();
    const char* rel = nullptr;
    if (std::strcmp(guestPath, "/app") == 0 && allowDirRoot) {
      outSdPath = appDir;
      return true;
    }
    if (std::strncmp(guestPath, "/app/", 5) == 0) {
      rel = guestPath + 5;
    } else if (std::strcmp(guestPath, appDir.c_str()) == 0 && allowDirRoot) {
      outSdPath = appDir;
      return true;
    } else if (std::strncmp(guestPath, appDir.c_str(), appDir.size()) == 0 && guestPath[appDir.size()] == '/') {
      rel = guestPath + appDir.size() + 1;
    } else {
      return false;
    }
    if (!allowDirRoot && rel[0] == '\0') return false;
    if (!hasSafeRelativeComponents(rel)) return false;
    outSdPath = rel[0] ? (appDir + "/" + rel) : appDir;
    return true;
  }

  DessenAppActivity& owner_;
};

DessenAppActivity::DessenAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest)
    : Activity("DessenApp", renderer, mappedInput),
      manifest_(std::move(manifest)),
      appDir_(std::string(xapp::kAppDataRootDir) + "/" + manifest_.id) {}

DessenAppActivity::~DessenAppActivity() { teardownDessen(); }

std::unique_ptr<Activity> DessenAppActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                    const xapp::Manifest& manifest) {
  return makeUniqueNoThrow<DessenAppActivity>(renderer, mappedInput, manifest);
}

void DessenAppActivity::releaseAppWifi() {
  wifiLease_.reset();
  if (wifiOwnedByApp_) {
    wifiOwnedByApp_ = false;
    if (!devmode::holdsRadio()) {
      if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
  }
}

int DessenAppActivity::startWifiConnect() {
  workerClose();
  if (WiFi.status() == WL_CONNECTED) return 0;
  if (!wifiPolicy_.mayJoin(inAppLoop_, linkActive_, millis())) return DSN_ERR_IO;
  if (kbOpen_ || kbPendingOpen_ || wifiOpen_ || wifiPendingOpen_) return DSN_ERR_UNAVAILABLE;
  wifiState_ = 0;
  wifiPendingOpen_ = true;
  return dessen::kPending;
}

int DessenAppActivity::pollAsyncOp() {
  if (wifiPendingOpen_ || wifiOpen_) return dessen::kPending;
  if (wifiState_ != 0) {
    const int32_t st = wifiState_;
    wifiState_ = 0;
    return st > 0 ? 0 : DSN_ERR_CANCELLED;
  }
  return pollTextInput();
}

bool DessenAppActivity::ensureWifi() {
  workerClose();
  if (WiFi.status() == WL_CONNECTED) return true;
  if (!wifiPolicy_.mayJoin(inAppLoop_, linkActive_, millis())) return false;

  wifiLease_.reset();
  GUI.drawPopup(renderer, tr(STR_CONNECTING_SAVED_WIFI));
  requestUpdate();

  std::string message;
  wifiLease_ = makeUniqueNoThrow<live::engine::RadioLease>(message);
  const bool connected = wifiLease_ && WiFi.status() == WL_CONNECTED;
  wifiPolicy_.joinFinished(connected, millis());
  if (!connected) {
    wifiLease_.reset();
    LOG_ERR(kLogTag, "[%s] Wi-Fi join failed: %s", manifest_.id.c_str(), message.c_str());
  }
  return connected;
}

bool DessenAppActivity::ensureImuEnabled() {
  if (imuActive_) return true;
  if (!halTiltSensor.wakeForApp()) return false;
  imuActive_ = true;
  return true;
}

bool DessenAppActivity::readImuAccelMg(int32_t out3[3]) const {
  if (!imuActive_ || !out3) return false;
  return halTiltSensor.readAccelMg(out3);
}

int DessenAppActivity::startTextInput(const char* prompt, const char* initial, char* out, const uint32_t cap,
                                      const uint8_t inputType) {
  if (!out || cap == 0) return DSN_ERR_INVALID;
  if (kbOpen_ || kbPendingOpen_) return DSN_ERR_UNAVAILABLE;
  kbOut_ = out;
  kbOutCap_ = cap;
  kbTitle_ = (prompt && prompt[0]) ? prompt : "Enter Text";
  kbInitial_ = initial ? initial : "";
  kbMaxLen_ = std::clamp<size_t>(cap > 1 ? cap - 1 : 1, 1, 512);
  kbInputType_ = inputType;
  kbState_ = 0;
  kbResult_.clear();
  kbPendingOpen_ = true;
  return dessen::kPending;
}

int DessenAppActivity::pollTextInput() {
  if (kbPendingOpen_ || kbOpen_ || kbState_ == 0) return dessen::kPending;
  const int32_t st = kbState_;
  char* out = kbOut_;
  const uint32_t cap = kbOutCap_;
  kbState_ = 0;
  kbOut_ = nullptr;
  kbOutCap_ = 0;
  if (st < 0 || !out || cap == 0) return DSN_ERR_CANCELLED;
  const size_t n = std::min(kbResult_.size(), static_cast<size_t>(cap - 1));
  if (n > 0) std::memcpy(out, kbResult_.data(), n);
  out[n] = '\0';
  return static_cast<int>(n);
}

int DessenAppActivity::linkStart(const uint16_t gameId) {
  workerClose();
  linkStop();
  releaseAppWifi();
  linkRadio_ = makeUniqueNoThrow<linkplay::Radio>();
  linkSession_ = makeUniqueNoThrow<linkplay::Session>();
  if (!linkRadio_ || !linkSession_ || !linkRadio_->begin()) {
    linkStop();
    return 0;
  }
  linkSession_->begin(*linkRadio_, gameId, player::name(), millis());
  linkActive_ = true;
  return 1;
}

int DessenAppActivity::linkUpdate() {
  if (!linkActive_ || !linkSession_) return 0;
  linkSession_->tick(millis());
  switch (linkSession_->state()) {
    case linkplay::Session::State::Searching:
      return 1;
    case linkplay::Session::State::Playing:
      return linkSession_->myTurn() ? 2 : 3;
    case linkplay::Session::State::Ended:
      return 4;
    default:
      return 0;
  }
}

int DessenAppActivity::linkIsFirst() const { return (linkActive_ && linkSession_ && linkSession_->isHost()) ? 1 : 0; }

int DessenAppActivity::linkPeerName(char* out, const uint32_t cap) const {
  if (!out || cap == 0) return 0;
  out[0] = '\0';
  if (!linkActive_ || !linkSession_) return 0;
  const char* name = linkSession_->peerName();
  if (!name) return 0;
  const size_t n = std::min<size_t>(std::strlen(name), static_cast<size_t>(cap - 1));
  std::memcpy(out, name, n);
  out[n] = '\0';
  return static_cast<int>(n);
}

int DessenAppActivity::linkSend(const uint8_t* data, const uint32_t len) {
  if (!linkActive_ || !linkSession_ || len > 192) return 0;
  return linkSession_->submit(data, static_cast<uint8_t>(len)) ? 1 : 0;
}

int DessenAppActivity::linkRecv(uint8_t* out, const uint32_t cap) {
  if (!linkActive_ || !linkSession_ || !linkSession_->hasIncoming() || cap == 0) return 0;
  uint8_t len = 0;
  const uint8_t maxCap = static_cast<uint8_t>(std::min<uint32_t>(cap, 255));
  if (!linkSession_->takeIncoming(out, maxCap, len)) return 0;
  return static_cast<int>(len);
}

int DessenAppActivity::linkSay(const uint8_t note) {
  if (!linkActive_ || !linkSession_) return 0;
  return linkSession_->announce(&note, 1) ? 1 : 0;
}

int DessenAppActivity::linkTakeSay() {
  if (!linkActive_ || !linkSession_) return -1;
  uint8_t note = 0;
  uint8_t len = 0;
  if (!linkSession_->takeAnnouncement(&note, 1, len) || len != 1) return -1;
  return static_cast<int>(note);
}

void DessenAppActivity::linkStop() {
  if (linkSession_) {
    linkSession_->leave();
    linkSession_.reset();
  }
  if (linkRadio_) {
    linkRadio_->end();
    linkRadio_.reset();
  }
  linkActive_ = false;
}

namespace {
constexpr int kWorkerExit = 1;
constexpr int kWorkerYield = 2;
}  // namespace

struct DessenAppActivity::WorkerState {
  dvm_t vm{};
  uint8_t* mem = nullptr;
  size_t memCap = 0;
  uint8_t stdinBuf[kWorkerStdinCap]{};
  uint32_t stdinHead = 0;
  uint32_t stdinTail = 0;
  uint32_t stdinCount = 0;
  uint8_t stdoutBuf[kWorkerStdoutCap]{};
  uint32_t stdoutHead = 0;
  uint32_t stdoutTail = 0;
  uint32_t stdoutCount = 0;
  bool open = false;
  bool exited = false;
  bool faulted = false;
  int exitCode = 0;

  ~WorkerState() {
    if (mem) std::free(mem);
  }
};

namespace {
int workerEcall(dvm_t* vm, void* ctx) {
  auto* w = static_cast<DessenAppActivity::WorkerState*>(ctx);
  uint32_t* a = &vm->x[10];
  switch (vm->x[17]) {
    case 0:  // worker_exit(code)
      w->exited = true;
      w->exitCode = static_cast<int>(a[0]);
      return kWorkerExit;
    case 1: {  // worker_read(buf, cap) -> i32
      const uint32_t cap = a[1];
      uint8_t* dst = static_cast<uint8_t*>(dvm_ptr(vm, a[0], cap));
      if (!dst) {
        a[0] = static_cast<uint32_t>(DSN_ERR_INVALID);
        return 0;
      }
      const uint32_t n = std::min(cap, w->stdinCount);
      for (uint32_t i = 0; i < n; ++i) {
        dst[i] = w->stdinBuf[w->stdinTail];
        w->stdinTail = (w->stdinTail + 1u) % kWorkerStdinCap;
      }
      w->stdinCount -= n;
      a[0] = n;
      return 0;
    }
    case 2: {  // worker_write(buf, len) -> i32
      const uint32_t len = a[1];
      const uint8_t* src = static_cast<const uint8_t*>(dvm_ptr(vm, a[0], len));
      if (!src) {
        a[0] = static_cast<uint32_t>(DSN_ERR_INVALID);
        return 0;
      }
      const uint32_t freeSpace = kWorkerStdoutCap - w->stdoutCount;
      const uint32_t n = std::min(len, freeSpace);
      for (uint32_t i = 0; i < n; ++i) {
        w->stdoutBuf[w->stdoutHead] = src[i];
        w->stdoutHead = (w->stdoutHead + 1u) % kWorkerStdoutCap;
      }
      w->stdoutCount += n;
      a[0] = n;
      return 0;
    }
    case 3:  // worker_millis() -> u32
      a[0] = static_cast<uint32_t>(millis());
      return 0;
    case 4:  // worker_yield()
      return kWorkerYield;
    default:
      a[0] = static_cast<uint32_t>(DSN_ERR_UNAVAILABLE);
      return 0;
  }
}
}  // namespace

int DessenAppActivity::workerOpen(const std::string& sdPath, const uint32_t memKb) {
  if (!manifest_.permStorage) return DSN_ERR_DENIED;
  if (memKb == 0) return DSN_ERR_INVALID;
#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
#if !defined(BOARD_HAS_PSRAM)
  return DSN_ERR_UNAVAILABLE;
#else
  if (!psramFound()) return DSN_ERR_UNAVAILABLE;
#endif
#endif
  // PSRAM mutual-exclusion invariant: never hold a worker arena alongside Wi-Fi or LinkPlay.
  if (wifiLease_ || WiFi.status() == WL_CONNECTED || wifiOpen_ || wifiPendingOpen_ || linkActive_) {
    return DSN_ERR_UNAVAILABLE;
  }

  workerClose();

  HalFile f;
  if (!Storage.openFileForRead(kLogTag, sdPath.c_str(), f)) return DSN_ERR_IO;
  const size_t fileSize = f.size();
  if (fileSize < 16 || fileSize > kMaxWorkerMemBytes) return DSN_ERR_INVALID;

  size_t cap = std::max(static_cast<size_t>(memKb) * 1024u, fileSize + kGuestHeadroomBytes);
  cap = std::clamp<size_t>(cap, kMinGuestMemBytes, kMaxWorkerMemBytes);
  cap = (cap + 3u) & ~size_t(3u);

  auto state = makeUniqueNoThrow<WorkerState>();
  if (!state) return DSN_ERR_IO;
#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
  state->mem = static_cast<uint8_t*>(heap_caps_aligned_alloc(4, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!state->mem) {
    state->mem = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
#else
  state->mem = static_cast<uint8_t*>(std::malloc(cap));
#endif
  if (!state->mem) return DSN_ERR_UNAVAILABLE;
  state->memCap = cap;

  const size_t n = f.read(state->mem, fileSize);
  if (n != fileSize) return DSN_ERR_IO;
  if (dvm_load(&state->vm, state->mem, static_cast<uint32_t>(fileSize), static_cast<uint32_t>(cap)) != DVM_LOAD_OK) {
    return DSN_ERR_INVALID;
  }

  state->open = true;
  worker_ = std::move(state);
  LOG_INF(kLogTag, "[%s] Worker opened (%u bytes, %u KB PSRAM arena)", manifest_.id.c_str(),
          static_cast<unsigned>(fileSize), static_cast<unsigned>(cap / 1024u));
  return 0;
}

int DessenAppActivity::workerSend(const uint8_t* data, const uint32_t len) {
  if (!worker_ || !worker_->open || worker_->exited || worker_->faulted) return DSN_ERR_INVALID;
  if (len == 0) return 0;
  if (!data) return DSN_ERR_INVALID;
  const uint32_t freeSpace = kWorkerStdinCap - worker_->stdinCount;
  const uint32_t n = std::min(len, freeSpace);
  for (uint32_t i = 0; i < n; ++i) {
    worker_->stdinBuf[worker_->stdinHead] = data[i];
    worker_->stdinHead = (worker_->stdinHead + 1u) % kWorkerStdinCap;
  }
  worker_->stdinCount += n;
  return static_cast<int>(n);
}

int DessenAppActivity::workerStep(uint32_t budget, uint8_t* resp, const uint32_t cap) {
  if (!worker_ || !worker_->open || !resp || cap == 0) return DSN_ERR_INVALID;
  budget = std::clamp<uint32_t>(budget, 1000u, 500000u);

  if (!worker_->exited && !worker_->faulted && worker_->stdoutCount < (kWorkerStdoutCap * 3u) / 4u) {
    const int rc = dvm_run(&worker_->vm, budget, workerEcall, worker_.get());
    if (rc < 0) {
      worker_->faulted = true;
    } else if (rc == kWorkerExit) {
      worker_->exited = true;
    }
  }

  if (worker_->stdoutCount > 0) {
    const uint32_t n = std::min(worker_->stdoutCount, cap);
    for (uint32_t i = 0; i < n; ++i) {
      resp[i] = worker_->stdoutBuf[worker_->stdoutTail];
      worker_->stdoutTail = (worker_->stdoutTail + 1u) % kWorkerStdoutCap;
    }
    worker_->stdoutCount -= n;
    return static_cast<int>(n);
  }
  if (worker_->faulted) return DSN_ERR_INVALID;
  if (worker_->exited) return DSN_ERR_IO;
  return 0;
}

int DessenAppActivity::workerClose() {
  if (worker_) {
    worker_.reset();
    LOG_INF(kLogTag, "[%s] Worker closed", manifest_.id.c_str());
  }
  return 0;
}

void DessenAppActivity::pushTouchSample(const int16_t x, const int16_t y, const uint16_t flags) {
  const uint16_t head = touchHead_.load(std::memory_order_relaxed);
  const uint16_t tail = touchTail_.load(std::memory_order_acquire);
  const uint16_t used = static_cast<uint16_t>((head + kTouchRingCap - tail) % kTouchRingCap);
  // Reserve 2 slots so down/up edges still fit even if a long stroke fills move slots.
  const uint16_t limit = (flags == DSN_XS_TOUCH_MOVE) ? (kTouchRingCap - 3) : (kTouchRingCap - 1);
  if (used >= limit) return;
  touchRing_[head] = {x, y, flags};
  touchHead_.store(static_cast<uint16_t>((head + 1) % kTouchRingCap), std::memory_order_release);
}

bool DessenAppActivity::hasPendingTouch() const {
  return touchTail_.load(std::memory_order_acquire) != touchHead_.load(std::memory_order_acquire);
}

bool DessenAppActivity::popTouchSample(int16_t& x, int16_t& y, uint16_t& flags) {
  const uint16_t tail = touchTail_.load(std::memory_order_relaxed);
  if (tail == touchHead_.load(std::memory_order_acquire)) return false;
  const TouchSample s = touchRing_[tail];
  touchTail_.store(static_cast<uint16_t>((tail + 1) % kTouchRingCap), std::memory_order_release);
  x = static_cast<int16_t>(s.x - safeInsetLeft_);
  y = static_cast<int16_t>(s.y - safeInsetTop_);
  flags = s.flags;
  return true;
}

void DessenAppActivity::setError(const char* stage, const char* detail) {
  running_ = false;
  errorTitle_ = stage ? stage : "APP ERROR";
  errorDetail_ = detail ? detail : "UNKNOWN ERROR";
  LOG_ERR(kLogTag, "[%s] %s: %s", manifest_.id.c_str(), errorTitle_.c_str(), errorDetail_.c_str());
}

bool DessenAppActivity::loadAndInitDessen() {
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, manifest_.wasmPath.c_str(), f)) {
    setError("LOAD FAILED", "COULD NOT OPEN APP.DVM");
    return false;
  }
  const size_t fileSize = f.size();
  if (fileSize < 16 || fileSize > kMaxGuestMemBytes) {
    setError("LOAD FAILED", "INVALID DVM SIZE");
    return false;
  }

  guestMemCap_ = allocAlignedGuestMemSize(fileSize, manifest_.memoryKb);
#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
  guestMem_ = static_cast<uint8_t*>(heap_caps_aligned_alloc(4, guestMemCap_, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!guestMem_)
    guestMem_ = static_cast<uint8_t*>(heap_caps_malloc(guestMemCap_, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!guestMem_) guestMem_ = static_cast<uint8_t*>(std::malloc(guestMemCap_));
#else
  guestMem_ = static_cast<uint8_t*>(std::malloc(guestMemCap_));
#endif
  if (!guestMem_) {
    guestMemCap_ = 0;
    setError("OUT OF MEMORY", "FAILED TO ALLOCATE DVM MEMORY");
    return false;
  }

  const size_t n = f.read(guestMem_, fileSize);
  if (n != fileSize) {
    setError("LOAD FAILED", "SHORT READ ON APP.DVM");
    return false;
  }

  services_ = makeUniqueNoThrow<HostServices>(*this);
  if (!services_) {
    setError("OUT OF MEMORY", "FAILED TO ALLOCATE DVM SERVICES");
    return false;
  }

  host_.setServices(services_.get());
#ifdef BOARD_HAS_PSRAM
  host_.setPsram(true);
#else
  host_.setPsram(false);
#endif
  host_.setRandom([]() -> uint32_t { return toybox::seed(); });

  if (!host_.load(guestMem_, static_cast<uint32_t>(fileSize), static_cast<uint32_t>(guestMemCap_))) {
    setError("INVALID APP", "BAD DVM HEADER OR MEMORY SIZE");
    return false;
  }

  running_ = true;
  LOG_INF(kLogTag, "Started %s (%u bytes dvm, %u KB mem)", manifest_.id.c_str(), static_cast<unsigned>(fileSize),
          static_cast<unsigned>(guestMemCap_ / 1024u));
  return true;
}

void DessenAppActivity::teardownDessen() {
  workerClose();
  if (imuActive_) {
    halTiltSensor.sleepForApp();
    imuActive_ = false;
  }
  linkStop();
  releaseAppWifi();
  host_.setServices(nullptr);
  services_.reset();
  running_ = false;
  needsDisplay_.store(false, std::memory_order_relaxed);
  pendingInput_ = PendingInput{};
  backButtonRect_ = fui::Rect{};
  kbOut_ = nullptr;
  kbOutCap_ = 0;
  if (guestMem_) {
    std::free(guestMem_);
    guestMem_ = nullptr;
    guestMemCap_ = 0;
  }
}

void DessenAppActivity::drainInitialFrame() {
  fui::GfxRendererTarget target = makeUiTarget(renderer);
  const fui::DeviceContext device = target.deviceContext();
  safeInsetLeft_ = device.safeArea.left;
  safeInsetTop_ = device.safeArea.top;
  const fui::InputSnapshot emptySnap{};

  for (int i = 0; i < kMaxInitSlices; ++i) {
    const dessen::State st = host_.step(target, device, emptySnap, dessen::FreeInkHost::SwipeNone, kStepBudget);
    if (host_.takeRefreshRequest()) {
      pendingRefreshMode_ = host_.takeRefreshMode();
      needsDisplay_.store(true, std::memory_order_release);
      return;
    }
    if (st == dessen::State::Faulted) {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "PC 0x%08X ADDR 0x%08X", static_cast<unsigned>(host_.vm().pc),
                    static_cast<unsigned>(host_.vm().fault_addr));
      setError("VM FAULT", buf);
      return;
    }
    if (st != dessen::State::Running || kbPendingOpen_) break;
  }
}

void DessenAppActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);
  if (loadAndInitDessen()) {
    drainInitialFrame();
  }
  requestUpdate(true);
}

void DessenAppActivity::onExit() {
  teardownDessen();
  Activity::onExit();
}

void DessenAppActivity::loop() {
  if (!running_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      shelf::leave(renderer, mappedInput);
    }
    return;
  }

  if (kbOpen_) return;

  int tx = 0;
  int ty = 0;
  const bool touchDownEdge = mappedInput.wasScreenTouchPressed(tx, ty);
  int hx = 0;
  int hy = 0;
  const bool touchHeld = mappedInput.isScreenTouchHeld(hx, hy);
  const bool touchUpEdge = mappedInput.wasScreenTouchReleased();
  // Capture stroke points BEFORE acquiring RenderLock so fast drags keep
  // collecting smooth samples while the e-ink display refreshes.
  if (touchDownEdge) {
    if (touchWasDown_) {
      pushTouchSample(touchLastX_, touchLastY_, DSN_XS_TOUCH_UP);
    }
    touchWasDown_ = true;
    touchLastX_ = static_cast<int16_t>(tx);
    touchLastY_ = static_cast<int16_t>(ty);
    pushTouchSample(touchLastX_, touchLastY_, DSN_XS_TOUCH_DOWN);
  } else if (touchHeld) {
    const int16_t cx = static_cast<int16_t>(hx);
    const int16_t cy = static_cast<int16_t>(hy);
    if (!touchWasDown_) {
      touchWasDown_ = true;
      touchLastX_ = cx;
      touchLastY_ = cy;
      pushTouchSample(cx, cy, DSN_XS_TOUCH_DOWN);
    } else if (std::abs(cx - touchLastX_) >= 2 || std::abs(cy - touchLastY_) >= 2) {
      touchLastX_ = cx;
      touchLastY_ = cy;
      pushTouchSample(cx, cy, DSN_XS_TOUCH_MOVE);
    }
  }
  if ((touchUpEdge || (!touchHeld && !touchDownEdge)) && touchWasDown_) {
    touchWasDown_ = false;
    pushTouchSample(touchLastX_, touchLastY_, DSN_XS_TOUCH_UP);
  }

  PendingInput captured;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    captured.snap.back = true;
    captured.valid = true;
  } else if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, kLongPressThresholdMs)) {
    captured.snap.confirm = true;
    captured.held = true;
    captured.valid = true;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    captured.snap.confirm = true;
    captured.valid = true;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    captured.snap.prev = true;
    captured.sideways = true;
    captured.valid = true;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    captured.snap.next = true;
    captured.sideways = true;
    captured.valid = true;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    captured.snap.prev = true;
    captured.valid = true;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    captured.snap.next = true;
    captured.valid = true;
  }

  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Up:
      captured.swipe = dessen::FreeInkHost::SwipeUp;
      captured.valid = true;
      break;
    case MappedInputManager::SwipeDir::Down:
      captured.swipe = dessen::FreeInkHost::SwipeDown;
      captured.valid = true;
      break;
    case MappedInputManager::SwipeDir::Left:
      captured.swipe = dessen::FreeInkHost::SwipeLeft;
      captured.valid = true;
      break;
    case MappedInputManager::SwipeDir::Right:
      captured.swipe = dessen::FreeInkHost::SwipeRight;
      captured.valid = true;
      break;
    default:
      break;
  }

  int lpX = 0;
  int lpY = 0;
  int tapX = 0;
  int tapY = 0;
  if (mappedInput.wasScreenLongPress(lpX, lpY)) {
    captured.snap.touchReleased = true;
    captured.snap.longPress = true;
    captured.snap.touchX = static_cast<int16_t>(lpX);
    captured.snap.touchY = static_cast<int16_t>(lpY);
    captured.valid = true;
  } else if (mappedInput.wasScreenTapped(tapX, tapY)) {
    captured.snap.touchReleased = true;
    captured.snap.touchX = static_cast<int16_t>(tapX);
    captured.snap.touchY = static_cast<int16_t>(tapY);
    captured.valid = true;
  }

  if (captured.valid) {
    pendingInput_ = captured;
  }

  if (needsDisplay_.load(std::memory_order_acquire)) return;

  bool shouldLeave = false;
  bool shouldOpenKb = false;
  bool shouldOpenWifi = false;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    if (needsDisplay_.load(std::memory_order_relaxed)) return;

    fui::GfxRendererTarget target = makeUiTarget(renderer);
    const fui::DeviceContext device = target.deviceContext();
    safeInsetLeft_ = device.safeArea.left;
    safeInsetTop_ = device.safeArea.top;

    PendingInput input = pendingInput_;
    pendingInput_ = PendingInput{};
    if (input.snap.touchReleased && !backButtonRect_.empty() &&
        backButtonRect_.contains(input.snap.touchX, input.snap.touchY)) {
      input.snap.back = true;
      input.snap.touchReleased = false;
    }

    const fui::InputSnapshot emptySnap{};
    if (input.valid || hasPendingTouch()) wifiPolicy_.noteInput(static_cast<uint32_t>(millis()));
    inAppLoop_ = true;
    for (int slice = 0; slice < kMaxLoopSlices; ++slice) {
      const bool first = (slice == 0);
      if (first && input.sideways) host_.markSideways();
      if (first && input.held) host_.markHeld();
      const dessen::State st = host_.step(target, device, first ? input.snap : emptySnap,
                                          first ? input.swipe : dessen::FreeInkHost::SwipeNone, kStepBudget);
      if (host_.takeRefreshRequest()) {
        pendingRefreshMode_ = host_.takeRefreshMode();
        needsDisplay_.store(true, std::memory_order_release);
        requestUpdate(true);
        break;
      }
      if (st == dessen::State::Exited || st == dessen::State::Launch) {
        shouldLeave = true;
        break;
      }
      if (st == dessen::State::Faulted) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "PC 0x%08X ADDR 0x%08X", static_cast<unsigned>(host_.vm().pc),
                      static_cast<unsigned>(host_.vm().fault_addr));
        setError("VM FAULT", buf);
        requestUpdate(true);
        break;
      }
      if (st != dessen::State::Running || kbPendingOpen_ || wifiPendingOpen_) break;
    }
    inAppLoop_ = false;
    shouldOpenKb = kbPendingOpen_;
    kbPendingOpen_ = false;
    shouldOpenWifi = wifiPendingOpen_;
    wifiPendingOpen_ = false;
  }

  if (shouldLeave) {
    shelf::leave(renderer, mappedInput);
    return;
  }
  if (shouldOpenKb) {
    const InputType it = (kbInputType_ == DSN_XS_KB_PASSWORD) ? InputType::Password
                         : (kbInputType_ == DSN_XS_KB_URL)    ? InputType::Url
                                                              : InputType::Text;
    auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, kbTitle_, kbInitial_, kbMaxLen_, it);
    if (!kb) {
      LOG_ERR(kLogTag, "[%s] OOM launching keyboard", manifest_.id.c_str());
      kbState_ = -1;
      return;
    }
    kbOpen_ = true;
    startActivityForResult(std::move(kb), [this](const ActivityResult& result) {
      kbOpen_ = false;
      if (result.isCancelled) {
        kbState_ = -1;
        kbResult_.clear();
      } else {
        kbState_ = 1;
        kbResult_ = std::get<KeyboardResult>(result.data).text;
      }
    });
    return;
  }
  if (shouldOpenWifi) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiState_ = 1;
      requestUpdate();
    } else {
      auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
      if (!wifi) {
        LOG_ERR(kLogTag, "[%s] OOM launching WifiSelectionActivity", manifest_.id.c_str());
        wifiState_ = -1;
        wifiPolicy_.joinFinished(false, millis());
        requestUpdate();
      } else {
        wifiOpen_ = true;
        startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
          wifiOpen_ = false;
          const bool connected = !result.isCancelled && WiFi.status() == WL_CONNECTED;
          if (connected) wifiOwnedByApp_ = true;
          wifiState_ = connected ? 1 : -1;
          wifiPolicy_.joinFinished(connected, millis());
          requestUpdate();
        });
      }
    }
  }
}

void DessenAppActivity::renderErrorScreen() {
  renderer.clearScreen();
  fui::GfxRendererTarget target = toybox::makeTarget(renderer);
  const fui::InputSnapshot noInput{};
  toybox::Frame frame(target, target.deviceContext(), noInput, interactions_);
  toybox::Screen screen(frame);
  fui::HeaderProps header;
  header.title = manifest_.name.c_str();
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int margin = toybox::kMargin;
  const int full = sw - 2 * margin;
  const int cardY = toybox::kBodyTop + 48;
  const int cardH = std::max(200, sh - cardY - margin - 48);
  renderer.drawRect(margin, cardY, full, cardH, 3, true);

  auto drawWrapped = [&](const int fontId, const int x, const int y, const int w, const int h, const char* text) {
    if (!text || !text[0]) return;
    const int lineH = (fontId == toybox::kUiFontId ? toybox::kUiCut.inkHeight : toybox::kTileCut.inkHeight) + 10;
    const int maxLines = std::max(1, h / lineH);
    std::vector<std::string> lines;
    lines.reserve(static_cast<size_t>(maxLines));
    size_t pos = 0;
    const size_t n = std::strlen(text);
    while (pos < n && static_cast<int>(lines.size()) < maxLines) {
      while (pos < n && text[pos] == ' ') ++pos;
      if (pos >= n) break;
      size_t len = 0;
      size_t lastSpace = std::string::npos;
      std::string probe;
      while (pos + len < n && text[pos + len] != '\n') {
        probe.push_back(text[pos + len]);
        if (text[pos + len] == ' ') lastSpace = len;
        if (renderer.getTextWidth(fontId, probe.c_str()) > w) {
          if (lastSpace != std::string::npos && lastSpace > 0)
            len = lastSpace;
          else if (len == 0)
            len = 1;
          break;
        }
        ++len;
      }
      lines.emplace_back(text + pos, len);
      pos += len;
      while (pos < n && (text[pos] == ' ' || text[pos] == '\n')) ++pos;
    }
    int curY = y + std::max(0, (h - static_cast<int>(lines.size()) * lineH) / 2);
    for (const auto& l : lines) {
      const int lw = renderer.getTextWidth(fontId, l.c_str());
      toybox::drawCapsCentered(renderer, fontId, std::max(x, x + (w - lw) / 2), curY, lineH, l.c_str(), true);
      curY += lineH;
    }
  };

  drawWrapped(toybox::kUiFontId, margin + 16, cardY + 24, full - 32, 64, errorTitle_.c_str());
  drawWrapped(toybox::kTileFontId, margin + 16, cardY + 96, full - 32, std::max(48, cardH - 156), errorDetail_.c_str());
  drawWrapped(toybox::kTileFontId, margin + 16, cardY + cardH - 48, full - 32, 32, "PRESS BACK TO RETURN");
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void DessenAppActivity::render(RenderLock&&) {
  if (!running_) {
    renderErrorScreen();
    return;
  }

  needsDisplay_.exchange(false, std::memory_order_acq_rel);
  const uint8_t mode = pendingRefreshMode_;
  pendingRefreshMode_ = DSN_REFRESH_DEFAULT;
  HalDisplay::RefreshMode rm = HalDisplay::FAST_REFRESH;
  if (mode == DSN_REFRESH_HALF)
    rm = HalDisplay::HALF_REFRESH;
  else if (mode == DSN_REFRESH_FULL)
    rm = HalDisplay::FULL_REFRESH;
  renderer.displayBuffer(rm);
}
