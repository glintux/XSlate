#include "DessenFreeInk.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include <strings.h>

#include "../sdk/dessen_abi.h"
#include "DessenServices.h"

namespace dessen {
namespace {

using namespace freeink::ui;

enum { kExit = 1, kWait, kYield, kBusy, kLaunch }; // positive stop codes for dvm_run
constexpr uint32_t kStrMax = 200;  // longest text an app can pass in one call
constexpr uint32_t kPathMax = 255; // longest storage path

// The app's view of the screen: the safe area's size, and where its top-left
// corner sits on the panel.
struct View {
  int16_t width, height, originX, originY;
};

View viewOf(const DeviceContext& device) {
  const Rect safe = device.safeRect();
  if (safe.empty() || safe.x < 0 || safe.y < 0 || safe.right() > device.width || safe.bottom() > device.height)
    return View{device.width, device.height, 0, 0}; // nonsense insets: use the whole panel
  return View{safe.width, safe.height, safe.x, safe.y};
}

uint32_t eventOf(const InputSnapshot& in, View view, FreeInkHost::Swipe swipe, bool sideways, bool held) {
  if (in.confirm) return DSN_EV_CONFIRM | (held ? DSN_EV_HELD : 0);
  if (in.back) return DSN_EV_BACK;
  switch (swipe) {
    case FreeInkHost::SwipeUp: return DSN_EV_SWIPE_UP;
    case FreeInkHost::SwipeDown: return DSN_EV_SWIPE_DOWN;
    case FreeInkHost::SwipeLeft: return DSN_EV_SWIPE_LEFT;
    case FreeInkHost::SwipeRight: return DSN_EV_SWIPE_RIGHT;
    default: break;
  }
  if (in.swipeLeft) return DSN_EV_SWIPE_LEFT;
  if (in.swipeRight) return DSN_EV_SWIPE_RIGHT;
  const uint32_t key = sideways ? DSN_EV_SIDEWAYS : 0;
  if (in.prev || in.focusPrev) return DSN_EV_PREV | key;
  if (in.next || in.focusNext) return DSN_EV_NEXT | key;
  if (in.touchReleased) {  // a tap, or a press-and-hold, both with coordinates
    const int32_t x = in.touchX - view.originX, y = in.touchY - view.originY;
    if (in.touchX < 0 || in.touchY < 0 || x < 0 || y < 0 || x >= view.width || y >= view.height) return 0;
    const uint32_t kind = in.longPress ? DSN_EV_LONG_PRESS : DSN_EV_TAP;
    return kind | (static_cast<uint32_t>(x) & 0xfff) << 8 | (static_cast<uint32_t>(y) & 0xfff) << 20;
  }
  return 0;
}

// --- Sanitizers. Everything an app passes is untrusted; these are the only
// --- way app values reach the draw target. Used by the generated dispatch.

// NUL-terminated host copy of guest text, cut at kStrMax. NULL if out of range.
const char* guestStr(dvm_t* vm, uint32_t addr, uint32_t len, char* buf) {
  if (len > kStrMax) len = kStrMax;
  const void* s = dvm_ptr(vm, addr, len);
  if (!s) return nullptr;
  memcpy(buf, s, len);
  buf[len] = '\0';
  return buf;
}

// App rectangle -> panel rectangle, clipped to the safe area. Empty if nothing is left.
Rect clip(int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  if (w <= 0 || h <= 0 || x >= view.width || y >= view.height) return Rect{};
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (w > view.width - x) w = view.width - x;
  if (h > view.height - y) h = view.height - y;
  if (w <= 0 || h <= 0) return Rect{};
  return Rect{static_cast<int16_t>(x + view.originX), static_cast<int16_t>(y + view.originY), static_cast<int16_t>(w),
              static_cast<int16_t>(h)};
}

static_assert(offsetof(dsn_device_info, has_psram) == 21 && offsetof(dsn_device_info, hint_height) == 22 &&
                  sizeof(dsn_device_info) == 24,
              "dsn_device_info is read by offset in other languages");

// `hints` is the host's band along the bottom of the panel; the app is told
// how much of it falls inside its drawable area.
uint32_t writeDeviceInfo(const DeviceContext& device, View view, int hints, bool psram, uint8_t* out, uint32_t len) {
  dsn_device_info info{};
  info.width = static_cast<uint16_t>(view.width);
  info.height = static_cast<uint16_t>(view.height);
  info.panel_width = static_cast<uint16_t>(device.width);
  info.panel_height = static_cast<uint16_t>(device.height);
  info.inset_top = static_cast<uint16_t>(view.originY);
  info.inset_left = static_cast<uint16_t>(view.originX);
  info.inset_right = static_cast<uint16_t>(device.width - view.originX - view.width);
  info.inset_bottom = static_cast<uint16_t>(device.height - view.originY - view.height);
  info.min_touch = static_cast<uint16_t>(device.minTouchSize);
  info.has_touch = device.hasTouch;
  info.has_buttons = device.hasButtons;
  info.orientation = static_cast<uint8_t>(device.orientation);
  info.has_psram = psram;
  if (hints > 0) {
    const int32_t inside = view.originY + view.height - (device.height - hints);
    info.hint_height = static_cast<uint16_t>(inside < 0 ? 0 : inside > view.height ? view.height : inside);
  }
  const uint32_t n = len < sizeof info ? len : sizeof info; // older apps may ask for less
  memcpy(out, &info, n);
  return n;
}

// The overlap of two rectangles; zero-sized at a's corner when they do not meet.
Rect intersect(Rect a, Rect b) {
  const int32_t left = a.x > b.x ? a.x : b.x, top = a.y > b.y ? a.y : b.y;
  const int32_t right = a.right() < b.right() ? a.right() : b.right();
  const int32_t bottom = a.bottom() < b.bottom() ? a.bottom() : b.bottom();
  if (right <= left || bottom <= top) return Rect{a.x, a.y, 0, 0};
  return Rect{static_cast<int16_t>(left), static_cast<int16_t>(top), static_cast<int16_t>(right - left),
              static_cast<int16_t>(bottom - top)};
}

Paint paint(uint32_t color) {
  switch (color) {
    case DSN_BLACK: return Paint::solid(Color::Black);
    case DSN_LIGHT_GRAY: return Paint::solid(Color::LightGray);
    case DSN_DARK_GRAY: return Paint::solid(Color::DarkGray);
    case DSN_SCRIM: return Paint::dither(Color::LightGray);
    default: return Paint::solid(Color::White);
  }
}

// ---- Geometry. Every step runs under a clip of the safe area (and the app's
// ---- own clip, inside the firmware's), so the target cuts what crosses its
// ---- edge exactly. A target that cannot clip is handed only what lies
// ---- wholly inside the safe area: partly visible shapes are omitted, as
// ---- DrawTarget asks of its callers.

// The safe area as a panel rect.
Rect areaOf(View view) { return Rect{view.originX, view.originY, view.width, view.height}; }

// How far past the safe area geometry may reach: radius and stroke are at most
// 255, so a rect cut this far out draws the same on the panel, and no SDK loop
// walks much past it; points further out than kFar are refused (no overflow in
// any target's arithmetic, a bounded walk).
constexpr int32_t kReach = 1024, kFar = 8192;

bool crosses(int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  return x < 0 || y < 0 || x + w > view.width || y + h > view.height;
}

// An app rect in panel coordinates, cut to the safe area grown by kReach;
// empty when none of it shows, or when it crosses the edge of a target that
// cannot clip.
Rect shape(FreeInkHost& self, int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  if (clip(x, y, w, h, view).empty() || (!self.canClip() && crosses(x, y, w, h, view))) return Rect{};
  const int32_t l = x > -kReach ? x : -kReach, t = y > -kReach ? y : -kReach;
  const int32_t r = x + w < view.width + kReach ? x + w : view.width + kReach;
  const int32_t b = y + h < view.height + kReach ? y + h : view.height + kReach;
  return Rect{static_cast<int16_t>(l + view.originX), static_cast<int16_t>(t + view.originY),
              static_cast<int16_t>(r - l), static_cast<int16_t>(b - t)};
}

// App points in panel coordinates; false (draw nothing) for one further than
// kFar from the safe area, or past its edge on a target that cannot clip.
bool place(FreeInkHost& self, View view, Point* out, const int32_t* xy, int n) {
  const int32_t far = self.canClip() ? kFar : 0;
  for (int i = 0; i < n; i++) {
    const int32_t x = xy[2 * i], y = xy[2 * i + 1];
    if (x < -far || y < -far || x >= view.width + far || y >= view.height + far) return false;
    out[i] = Point{static_cast<int16_t>(x + view.originX), static_cast<int16_t>(y + view.originY)};
  }
  return true;
}

void drawLine(FreeInkHost& self, DrawTarget& target, View screen, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
              uint32_t width, uint32_t color) {
  const int32_t xy[4] = {x0, y0, x1, y1};
  Point p[2];
  if (place(self, screen, p, xy, 2))
    target.line(p[0], p[1], static_cast<uint8_t>(width < 1 ? 1 : width > 8 ? 8 : width), paint(color));
}

void drawTriangle(FreeInkHost& self, DrawTarget& target, View screen, const int32_t (&xy)[6], uint32_t color) {
  Point p[3];
  if (place(self, screen, p, xy, 3)) target.triangle(p[0], p[1], p[2], paint(color));
}

TextStyle textStyle(const FreeInkHost& self, uint32_t font, uint32_t align, uint32_t maxLines, uint32_t flags) {
  TextStyle st;
  st.font = self.fontFor(font);
  st.align = align == DSN_ALIGN_CENTER ? TextAlign::Center : align == DSN_ALIGN_RIGHT ? TextAlign::Right : TextAlign::Left;
  st.maxLines = static_cast<uint8_t>(maxLines < 1 ? 1 : maxLines > 16 ? 16 : maxLines);
  st.bold = flags & DSN_TEXT_BOLD;
  st.inverted = flags & DSN_TEXT_INVERTED;
  st.rotation = flags & DSN_TEXT_ROT_CW90 ? Rotation::CW90 : flags & DSN_TEXT_ROT_CCW90 ? Rotation::CCW90 : Rotation::None;
  return st;
}

// w <= 0 means "to the right screen edge"; h <= 0 means "as tall as maxLines".
uint32_t drawText(DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, const char* s,
                  TextStyle st) {
  const int16_t lh = target.lineHeight(st.font);
  if (w <= 0) w = screen.width - x;
  if (h <= 0) h = lh * st.maxLines;
  const Rect r = clip(x, y, w, h, screen);
  if (r.height < lh) return static_cast<uint32_t>(-1); // no room for even one line
  target.text(r, s, st);
  return 0;
}

uint32_t drawBitmap(FreeInkHost& self, DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, const uint8_t* data,
                    uint32_t dataLen, uint32_t bw, uint32_t bh, uint32_t format, uint32_t mode, uint32_t color,
                    uint32_t rotation) {
  // The full rect, so a partly shown bitmap keeps its scale and centring; the
  // step's clip cuts it. Bounded to kReach past the safe area, so the SDK's
  // walk over the rect stays bounded.
  if (clip(x, y, w, h, screen).empty() || format > DSN_BITMAP_BW || mode > DSN_BITMAP_STRETCH || rotation > 3 ||
      bw == 0 || bh == 0 || bw > INT16_MAX || bh > INT16_MAX || x < -kReach || y < -kReach ||
      x + w > screen.width + kReach || y + h > screen.height + kReach ||
      (!self.canClip() && crosses(x, y, w, h, screen)) || static_cast<uint64_t>((bw + 7) / 8) * bh > dataLen)
    return static_cast<uint32_t>(-1);
  BitmapRef ref;
  ref.data = data;
  ref.width = static_cast<uint16_t>(bw);
  ref.height = static_cast<uint16_t>(bh);
  ref.format = format == DSN_BITMAP_MASK ? BitmapFormat::Mask1 : BitmapFormat::BW1;
  ref.progmem = false;
  target.bitmap(Rect{static_cast<int16_t>(x + screen.originX), static_cast<int16_t>(y + screen.originY),
                     static_cast<int16_t>(w), static_cast<int16_t>(h)},
                ref, mode == DSN_BITMAP_STRETCH ? BitmapMode::Stretch : BitmapMode::Center, paint(color),
                static_cast<Rotation>(rotation));
  return 0;
}

// ---- Capability sanitizers. Every app value reaches a Services method only
// ---- through one of these. Each rejects bad input rather than trusting it. ----

Services* svc(FreeInkHost& self) { return self.services(); }

// Copy a guest path (raw bytes) into `buf` with the storage path rules: it must
// start with '/', hold no empty / "." / ".." component and no control bytes,
// and fit kPathMax. Returns false (and leaves buf untouched) on any violation.
bool guestPath(const uint8_t* p, uint32_t len, char* buf, uint32_t maxLen = kPathMax) {
  if (!p || len == 0 || len > maxLen || p[0] != '/') return false;
  for (uint32_t i = 0; i < len; i++)
    if (p[i] < 0x20 || p[i] == 0x7f) return false;
  // No "." or ".." path component (between slashes or at the ends).
  uint32_t start = 1;
  for (uint32_t i = 1; i <= len; i++) {
    if (i == len || p[i] == '/') {
      const uint32_t n = i - start;
      if (n == 0 && i != len) return false;                       // empty component (// )
      if (n == 1 && p[start] == '.') return false;                // .
      if (n == 2 && p[start] == '.' && p[start + 1] == '.') return false; // ..
      start = i + 1;
    }
  }
  memcpy(buf, p, len);
  buf[len] = '\0';
  return true;
}

int svcDeviceId(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  return svc(self) ? svc(self)->deviceId(reinterpret_cast<char*>(out), cap) : DSN_ERR_UNAVAILABLE;
}

// One entry for every storage op; `mode` picks it. `out`/`outLen` is the app's
// output buffer (read buffer for 'w'/'k'); `offset` only used by 'R', `expires` by 'k'.
int svcFs(FreeInkHost& self, char mode, const uint8_t* path, uint32_t pathLen, uint8_t* out, uint32_t outLen,
          uint32_t offset, uint32_t expires) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[kPathMax + 1];
  if (mode != 'a' && !guestPath(path, pathLen, pbuf)) return DSN_ERR_INVALID;
  switch (mode) {
    case 'r': return s->fsRead(pbuf, out, outLen);
    case 'R': return s->fsReadAt(pbuf, offset, out, outLen);
    case 'w': return s->fsWrite(pbuf, out, outLen);
    case 'l': return s->fsList(pbuf, reinterpret_cast<char*>(out), outLen);
    case 'd': return s->fsDelete(pbuf);
    case 'a': return s->fsAppDir(reinterpret_cast<char*>(out), outLen);
    case 'k': return s->keystore(pbuf, out, outLen, expires);
    default: return DSN_ERR_INVALID;
  }
}

// image_convert: both paths by the storage rules, and not the same file (the
// converter would read what it overwrites); a height of 2 to 2,048.
int svcImageConvert(FreeInkHost& self, const uint8_t* src, uint32_t srcLen, const uint8_t* dest, uint32_t destLen,
                    uint32_t height) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char from[kPathMax + 1], to[kPathMax + 1];
  // The card is FAT, where "/a.jpg" and "/A.JPG" are one file: the same path
  // in any case is refused, or the conversion would truncate its own source.
  if (height < 2 || height > 2048 || !guestPath(src, srcLen, from) || !guestPath(dest, destLen, to) ||
      !strcasecmp(from, to))
    return DSN_ERR_INVALID;
  return s->imageConvert(from, to, height);
}

int svcHash(FreeInkHost& self, int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) {
  if (algo != DSN_HASH_SHA1 && algo != DSN_HASH_SHA256) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->hash(algo, data, n, out, cap) : DSN_ERR_UNAVAILABLE;
}

int svcAes(FreeInkHost& self, int flags, const uint8_t* keyiv, uint32_t kl, const uint8_t* data, uint32_t n,
           uint8_t* out, uint32_t cap) {
  if (kl != 32) return DSN_ERR_INVALID;  // key16 || iv16
  // CBC input must be block-aligned except when padding is added on encrypt.
  const bool blockAligned = (n & 15) == 0;
  const bool padEncrypt = (flags & DSN_AES_ENCRYPT) && !(flags & DSN_AES_NOPAD);
  if (!blockAligned && !padEncrypt) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->aesCbc(flags, keyiv, data, n, out, cap) : DSN_ERR_UNAVAILABLE;
}

// RSA encrypt/decrypt/sign share one entry; `op` picks it.
int svcRsa(FreeInkHost& self, char op, int flags, const uint8_t* key, uint32_t kl, const uint8_t* data, uint32_t n,
           uint8_t* out, uint32_t cap) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  switch (op) {
    case 'e': return s->rsaEncrypt(key, kl, data, n, out, cap);
    case 'd': return s->rsaDecrypt(flags, key, kl, data, n, out, cap);
    case 's': return s->rsaSign(flags, key, kl, data, n, out, cap);
    default: return DSN_ERR_INVALID;
  }
}

int svcPkcs12(FreeInkHost& self, const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) {
  if (!pass) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->pkcs12Parse(p12, n, pass, out, cap) : DSN_ERR_UNAVAILABLE;
}

int svcClock(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  if (cap < 8) return DSN_ERR_TOO_BIG;
  return svc(self) ? svc(self)->clock(out) : DSN_ERR_UNAVAILABLE;
}

int svcAccel(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  if (cap < 6) return DSN_ERR_TOO_BIG;
  return svc(self) ? svc(self)->accel(out) : DSN_ERR_UNAVAILABLE;
}


int svcProgress(FreeInkHost& self, const uint8_t* path, uint32_t pathLen) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[DSN_BOOK_PATH_MAX + 1];
  if (!guestPath(path, pathLen, pbuf, DSN_BOOK_PATH_MAX)) return DSN_ERR_INVALID;
  return s->bookProgress(pbuf);
}

int svcBookCover(FreeInkHost& self, const uint8_t* path, uint32_t pathLen, uint32_t height,
                 uint8_t* pixels, uint32_t cap) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[DSN_BOOK_PATH_MAX + 1];
  if (!guestPath(path, pathLen, pbuf, DSN_BOOK_PATH_MAX)) return DSN_ERR_INVALID;
  return s->bookCover(pbuf, height, pixels, cap);
}

int svcXsTouchPop(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  Services* s = svc(self);
  if (!s) return 0;
  if (cap < sizeof(dsn_touch_sample_t)) return DSN_ERR_TOO_BIG;
  int16_t x = 0, y = 0;
  uint16_t flags = 0;
  if (s->xsTouchPop(&x, &y, &flags) <= 0) return 0;
  dsn_touch_sample_t sample{x, y, flags};
  memcpy(out, &sample, sizeof(sample));
  return 1;
}

int svcXsSleepAgenda(FreeInkHost& self, const uint8_t* text, uint32_t len) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  if (len > DSN_XS_SLEEP_AGENDA_MAX) return DSN_ERR_TOO_BIG;
  return s->xsSetSleepAgenda(reinterpret_cast<const char*>(text), len);
}

int svcXsFsSize(FreeInkHost& self, const uint8_t* path, uint32_t pathLen) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[kPathMax + 1];
  if (!guestPath(path, pathLen, pbuf)) return DSN_ERR_INVALID;
  return s->xsFsSize(pbuf);
}

int svcXsWorkerOpen(FreeInkHost& self, const uint8_t* path, uint32_t pathLen, uint32_t memKb) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  if (memKb == 0) return DSN_ERR_INVALID;
  char pbuf[kPathMax + 1];
  if (!guestPath(path, pathLen, pbuf)) return DSN_ERR_INVALID;
  return s->xsWorkerOpen(pbuf, memKb);
}

int svcXsWorkerSend(FreeInkHost& self, const uint8_t* data, uint32_t dataLen) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  if (dataLen > 4096u) return DSN_ERR_TOO_BIG;
  return s->xsWorkerSend(data, dataLen);
}

int svcXsWorkerStep(FreeInkHost& self, uint32_t budget, uint8_t* resp, uint32_t respCap) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  if (respCap == 0) return DSN_ERR_INVALID;
  return s->xsWorkerStep(budget, resp, respCap);
}

} // namespace

uint32_t FreeInkHost::nextRandom() {
  if (random_) return random_();
  uint32_t s = fallbackSeed_; // xorshift32
  s ^= s << 13, s ^= s >> 17, s ^= s << 5;
  return fallbackSeed_ = s;
}

FontId FreeInkHost::fontFor(uint32_t font) const {
  if (font <= DSN_FONT_TITLE) return static_cast<FontId>(font);
  if (font < DSN_FONT_PT_MIN || font > DSN_FONT_PT_MAX) return DSN_FONT_SMALL;
  if (pointFont_) return pointFont_(pointFontContext_, static_cast<uint8_t>(font));
  return font < 12 ? DSN_FONT_SMALL : font < 18 ? DSN_FONT_BODY : DSN_FONT_TITLE;
}

bool FreeInkHost::load(uint8_t* mem, uint32_t len, uint32_t memCap) {
  refresh_ = false;
  refreshMode_ = DSN_REFRESH_DEFAULT;
  waitTimed_ = false;
  waitDeadlineMs_ = 0;
  clipped_ = sideways_ = held_ = false;
#ifdef DESSEN_DESKTOP
  panic_[0] = '\0';
#endif
  state_ = dvm_load(&vm_, mem, len, memCap) == DVM_LOAD_OK ? State::Running : State::Faulted;
  return state_ == State::Running;
}

void FreeInkHost::randomBytesInto(uint8_t* out, uint32_t n) {
  if (services_ && services_->randomBytes(out, n)) return;
  for (uint32_t i = 0; i < n; i++) out[i] = static_cast<uint8_t>(nextRandom());
}

State FreeInkHost::step(DrawTarget& target, const DeviceContext& device, const InputSnapshot& input, Swipe swipe,
                        uint32_t budget) {
  const bool sideways = sideways_, held = held_; // about this step's input only, whatever the state
  sideways_ = held_ = false;
  if (state_ == State::Exited || state_ == State::Faulted) return state_;
  if (state_ == State::Busy) {
    const int code = services_ ? services_->poll() : DSN_ERR_IO;
    if (code == kPending) return state_; // still working; try again next tick
    vm_.x[10] = static_cast<uint32_t>(code); // result ready: resume the VM below
  } else if (state_ == State::Waiting) {
    const uint32_t ev = eventOf(input, viewOf(device), swipe, sideways, held);
    if (ev) {
      waitTimed_ = false;
      vm_.x[10] = ev; // wait_event's return value
    } else if (waitTimed_) {
      const uint32_t now = services_ ? services_->millisNow() : 0;
      const bool hasTouch = services_ && services_->xsHasTouchSample();
      if (!hasTouch && static_cast<int32_t>(now - waitDeadlineMs_) < 0) return state_;
      waitTimed_ = false;
      vm_.x[10] = 0;
    } else {
      return state_;
    }
  }
  target_ = &target;
  device_ = device;
  // The app's clip lives across steps; the firmware's is put back after each,
  // so nothing the firmware draws in between is clipped by the app.
  outerClip_ = target.clipRect();
  stepClip_ = intersect(clipped_ ? clip_ : areaOf(viewOf(device)), outerClip_);
  canClip_ = target.setClipRect(stepClip_);
  const int rc = dvm_run(&vm_, budget, onEcall, this);
  target.setClipRect(outerClip_);
  target_ = nullptr;
  state_ = rc == kExit     ? State::Exited
           : rc == kWait   ? State::Waiting
           : rc == kBusy   ? State::Busy
           : rc == kLaunch ? State::Launch
           : rc < 0        ? State::Faulted
                           : State::Running;
  return state_;
}

// Splits the app's labels into four printable, NUL-terminated strings and has
// the host draw them, outside the app's clip (the band is the host's, not the
// app's). Nothing to draw is not an error: a device without hints ignores it.
int FreeInkHost::buttonHints(const uint8_t* labels, uint32_t len) {
  char text[4][DSN_HINT_LABEL_MAX + 1] = {};
  uint32_t line = 0, used = 0;
  for (uint32_t i = 0; i < len; i++) {
    const uint8_t byte = labels[i];
    if (byte == '\n') {
      if (++line == 4) return -1;
      used = 0;
    } else if (byte < 0x20 || byte == 0x7f || used == DSN_HINT_LABEL_MAX) {
      return -1;
    } else {
      text[line][used++] = static_cast<char>(byte);
    }
  }
  const int height = services_ ? services_->buttonHintsHeight() : 0;
  if (!target_ || height <= 0 || height > device_.height) return 0;
  const char* const shown[4] = {text[0], text[1], text[2], text[3]};
  const Rect band{0, static_cast<int16_t>(device_.height - height), device_.width, static_cast<int16_t>(height)};
  target_->setClipRect(outerClip_);
  services_->drawButtonHints(*target_, band, shown);
  target_->setClipRect(stepClip_);
  return 0;
}

// clear: the whole panel white, past the safe area's clip (not past the app's).
void FreeInkHost::clear(DrawTarget& target) {
  target.setClipRect(clipped_ ? stepClip_ : outerClip_);
  target.fill(device_.screen(), Paint::solid(Color::White));
  target.setClipRect(stepClip_);
}

int FreeInkHost::setClip(int32_t x, int32_t y, int32_t w, int32_t h) {
  const View view = viewOf(device_);
  clipped_ = w >= 0 && h >= 0;
  Rect r = clipped_ ? clip(x, y, w, h, view) : areaOf(view);
  if (r.empty()) r = Rect{view.originX, view.originY, 0, 0}; // a clip nothing gets through
  clip_ = r;
  stepClip_ = intersect(r, outerClip_);
  return target_->setClipRect(stepClip_) ? 0 : DSN_ERR_UNAVAILABLE;
}


#ifdef DESSEN_DESKTOP
// The panic call, a desktop call: keeps why the app panicked (the Rust SDK's
// panic handler says it) for the runner, and ends the app with
// DSN_EXIT_PANIC. The text is cut to DSN_PANIC_TEXT_MAX bytes, not inside a
// UTF-8 character, a control byte (or DEL) shown as a space.
int FreeInkHost::panicked(const uint8_t* text, uint32_t len) {
  uint32_t keep = len < DSN_PANIC_TEXT_MAX ? len : DSN_PANIC_TEXT_MAX;
  while (keep > 0 && keep < len && (text[keep] & 0xc0) == 0x80) keep--;
  if (keep == 0) text = reinterpret_cast<const uint8_t*>("no message"), keep = 10;
  for (uint32_t i = 0; i < keep; i++) panic_[i] = text[i] < 0x20 || text[i] == 0x7f ? ' ' : static_cast<char>(text[i]);
  panic_[keep] = '\0';
  vm_.x[10] = static_cast<uint32_t>(DSN_EXIT_PANIC);
  return kExit;
}
#endif

int FreeInkHost::requestLaunch(int kind, const uint8_t* path, uint32_t pathLen) {
  launch_ = kind == 1   ? Launch::Reader
            : kind == 2 ? Launch::Settings
            : kind == 3 ? Launch::Browser
            : kind == 4 ? Launch::App
                        : Launch::None;
  launchPath_[0] = '\0';
  if (launch_ == Launch::None) {
    vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
    return 0;
  }
  // Reader and App both carry a path the firmware opens; validate it here.
  if (launch_ == Launch::Reader || launch_ == Launch::App) {
    if (!guestPath(path, pathLen, launchPath_, DSN_BOOK_PATH_MAX)) {
      launch_ = Launch::None;
      vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
      return 0;
    }
  }
  return kLaunch;
}

// --- async entry points, called from the generated dispatch. Each either
// --- completes synchronously (sets x[10], returns 0) or parks (returns kBusy).
namespace {
inline uint32_t u(int code) { return static_cast<uint32_t>(code); }
}

int FreeInkHost::requestLaunchHome(int dest) {
  if (dest < 0 || dest > 5) {
    vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
    return 0;
  }
  launch_ = Launch::Home;
  launchHomeDest_ = dest;
  return kLaunch;
}

// ---- HTTP: an app's request text, checked once here for every host ----
namespace {
// The longest request text an app can pass. Long enough for a pre-signed
// storage URL, which runs past 2,000 bytes.
constexpr uint32_t kRequestMax = 4096;

bool tokenByte(uint8_t byte) {
  return (byte >= '0' && byte <= '9') || ((byte | 0x20) >= 'a' && (byte | 0x20) <= 'z') ||
         (byte && strchr("!#$%&'*+-.^_`|~", byte));
}

// A header line: a token name, a colon, then printable bytes or tabs. The
// name's length, or 0 for a line that is not one.
uint32_t fieldName(const char* line, uint32_t len) {
  uint32_t colon = 0;
  while (colon < len && tokenByte(static_cast<uint8_t>(line[colon]))) colon++;
  if (colon == 0 || colon == len || line[colon] != ':') return 0;
  for (uint32_t at = colon + 1; at < len; at++) {
    const uint8_t byte = static_cast<uint8_t>(line[at]);
    if ((byte < ' ' && byte != '\t') || byte == 0x7f) return 0;
  }
  return colon;
}

// The HTTP client frames the request itself; an app's copy would contradict it.
bool framing(const char* name, uint32_t len) {
  for (const char* own = "host\0connection\0content-length\0transfer-encoding\0"; *own; own += strlen(own) + 1)
    if (strlen(own) == len && !strncasecmp(name, own, len)) return true;
  return false;
}

// Checks an app's request ("METHOD URL", then "Name: value" lines, '\n' or
// "\r\n" apart, a blank last line allowed) and lays it out in `text` as
// Services::netStart takes it. Every part is no longer than its line, so it is
// written in place, behind where it was read. The laid-out length, or 0 for a
// request it refuses. `text` holds `len` bytes and two to spare.
uint32_t parseRequest(char* text, uint32_t len) {
  const char* newline = static_cast<const char*>(memchr(text, '\n', len));
  uint32_t lineEnd = newline ? static_cast<uint32_t>(newline - text) : len;
  uint32_t next = newline ? lineEnd + 1 : len;
  if (lineEnd > 0 && text[lineEnd - 1] == '\r') lineEnd--;
  const char* space = static_cast<const char*>(memchr(text, ' ', lineEnd));
  if (!space) return 0;
  const uint32_t methodLen = static_cast<uint32_t>(space - text);
  if (!(methodLen == 3 && (!memcmp(text, "GET", 3) || !memcmp(text, "PUT", 3))) &&
      !(methodLen == 4 && !memcmp(text, "POST", 4)) && !(methodLen == 6 && !memcmp(text, "DELETE", 6)))
    return 0;
  if (methodLen + 1 == lineEnd) return 0;
  for (uint32_t at = methodLen + 1; at < lineEnd; at++)
    if (static_cast<uint8_t>(text[at]) <= ' ' || text[at] == 0x7f) return 0;
  text[methodLen] = text[lineEnd] = '\0';
  char* write = text + lineEnd + 1;
  while (next < len) {
    const char* end = static_cast<const char*>(memchr(text + next, '\n', len - next));
    const uint32_t stop = end ? static_cast<uint32_t>(end - text) : len;
    uint32_t last = stop;
    if (last > next && text[last - 1] == '\r') last--;
    const uint32_t from = next;
    next = end ? stop + 1 : len;
    if (last == from && next >= len) break;  // a blank last line ends the request
    const uint32_t nameLen = fieldName(text + from, last - from);
    if (!nameLen || framing(text + from, nameLen)) return 0;
    uint32_t value = from + nameLen + 1;
    while (value < last && (text[value] == ' ' || text[value] == '\t')) value++;
    memmove(write, text + from, nameLen);
    write[nameLen] = '\0';
    write += nameLen + 1;
    memmove(write, text + value, last - value);
    write[last - value] = '\0';
    write += last - value + 1;
  }
  *write = '\0';
  return static_cast<uint32_t>(write + 1 - text);
}

// A request laid out in a block of its own, sized to it and gone once the host
// has its copy: at kRequestMax it has no place on a firmware's stack.
struct Request {
  std::unique_ptr<char[]> text;
  uint32_t len = 0;  // 0: refused
  int error = DSN_ERR_INVALID;

  Request(const uint8_t* from, uint32_t size) {
    if (size > kRequestMax) return;
    text.reset(new (std::nothrow) char[size + 2]);
    if (!text) { error = DSN_ERR_IO; return; }
    memcpy(text.get(), from, size);
    len = parseRequest(text.get(), size);
  }
};
} // namespace

int FreeInkHost::beginNet(const uint8_t* head, uint32_t headLen, const uint8_t* body, uint32_t bodyLen, uint8_t* resp,
                          uint32_t respCap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  const Request request(head, headLen);
  if (!request.len) { vm_.x[10] = u(request.error); return 0; }
  const int code = services_->netStart(request.text.get(), request.len, body, bodyLen, resp, respCap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginFetch(const uint8_t* head, uint32_t headLen, const uint8_t* dest, uint32_t destLen) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  char path[kPathMax + 1];
  const Request request(head, headLen);
  if (!request.len) { vm_.x[10] = u(request.error); return 0; }
  if (request.text[0] != 'G' || !guestPath(dest, destLen, path)) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  const int code = services_->fetchStart(request.text.get(), request.len, path);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginTextInput(const char* prompt, uint8_t* out, uint32_t cap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  const int code = services_->textInputStart(prompt, reinterpret_cast<char*>(out), cap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginWifi() {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  const int code = services_->wifiConnectStart();
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginKeygen(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  if (bits != 1024 && bits != 2048) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  const int code = services_->keygenStart(bits, pub, pubCap, priv, privCap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginXsTextInput(const char* prompt, const uint8_t* initial, uint32_t initialLen, uint8_t* out,
                                  uint32_t cap, uint8_t inputType) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  char initBuf[257];
  const uint32_t copyLen = initialLen < 256 ? initialLen : 256;
  if (initial && copyLen > 0) memcpy(initBuf, initial, copyLen);
  initBuf[copyLen] = '\0';
  const int code = services_->xsTextInputStart(prompt, initBuf, reinterpret_cast<char*>(out), cap, inputType);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::requestRefresh(uint8_t mode) {
  refreshMode_ = mode <= DSN_REFRESH_FULL ? mode : DSN_REFRESH_DEFAULT;
  refresh_ = true;
  return kYield;
}

int FreeInkHost::waitTimed(uint32_t timeoutMs) {
  if (timeoutMs == 0) {
    vm_.x[10] = 0;
    waitTimed_ = false;
    return kYield;
  }
  const uint32_t now = services_ ? services_->millisNow() : 0;
  waitTimed_ = true;
  waitDeadlineMs_ = now + timeoutMs;
  return kWait;
}

int FreeInkHost::drawHeaderBand(const char* title) {
  if (!services_ || !target_) return DSN_ERR_UNAVAILABLE;
  target_->setClipRect(outerClip_);
  const int rc = services_->xsHeaderBand(*target_, device_, title);
  target_->setClipRect(stepClip_);
  return rc;
}

int FreeInkHost::drawToyboxText(uint8_t font, int32_t x, int32_t y, int32_t h, const char* s, uint8_t flags) {
  if (!services_ || !target_) return DSN_ERR_UNAVAILABLE;
  const View screen = viewOf(device_);
  if (x < -kFar || y < -kFar || x >= screen.width + kFar || y >= screen.height + kFar) return DSN_ERR_INVALID;
  const int32_t px = x + screen.originX;
  const int32_t py = y + screen.originY;
  return services_->xsDrawText(*target_, font, static_cast<int16_t>(px), static_cast<int16_t>(py),
                               static_cast<int16_t>(h), s, flags);
}

namespace {
#define DESSEN_DISPATCH_KINDS
#include "dessen_dispatch.inc"
#undef DESSEN_DISPATCH_KINDS
} // namespace

int FreeInkHost::onEcall(dvm_t* vm, void* selfPtr) {
  auto& self = *static_cast<FreeInkHost*>(selfPtr);
  DrawTarget& target = *self.target_;
  const View screen = viewOf(self.device_);
  uint32_t* a = &vm->x[10];
  const uint32_t num = vm->x[17];
  // Every pointer argument is checked, and the text copied, before the call
  // runs (kKinds, from abi/freeink.api): one outside the app's memory is -1
  // for every call alike. A call takes at most one text.
  void* p[7];
  char text[kStrMax + 1];
  uint32_t kinds = num < sizeof kKinds / sizeof kKinds[0] ? kKinds[num] : 0;
  for (uint32_t i = 0; kinds; i++, kinds = (kinds & ~0x101u) >> 1) {
    if (!(kinds & 0x101)) continue;
    p[i] = kinds & 0x100 ? const_cast<char*>(guestStr(vm, a[i], a[i + 1], text)) : dvm_ptr(vm, a[i], a[i + 1]);
    if (!p[i]) {
      a[0] = static_cast<uint32_t>(-1);
      return 0;
    }
  }

  switch (num) {
#include "dessen_dispatch.inc"
    default: a[0] = static_cast<uint32_t>(-1); // unknown call
  }
  return 0;
}

} // namespace dessen
