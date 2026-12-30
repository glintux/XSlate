// Capabilities a host grants to dessen apps: storage, crypto, network, clock,
// text input, board sensors. The firmware and the desktop runner each subclass
// this and install it with FreeInkHost::setServices(). An un-overridden method
// returns DSN_ERR_UNAVAILABLE, which is how an app feature-detects at runtime.
//
// Nothing here names any protocol, vendor, or format: these are generic
// primitives. All buffers are host pointers the binding already bounds-checked
// against guest memory; the VM is parked for the duration of a call, so a
// buffer handed to an async *Start stays valid until its poll() completes.
#pragma once
#include <stdint.h>

namespace freeink::ui {
class DrawTarget;
struct DeviceContext;
struct Rect;
}

namespace dessen {

// Returned by an async *Start/poll when work is still in flight. Not a valid
// length (no app buffer is 2 GiB), so it never collides with a real result.
static constexpr int kPending = 0x7fffffff;

class Services {
 public:
  virtual ~Services() = default;

  // ---- core ----
  virtual uint32_t timeNow() { return 0; }                          // Unix seconds, 0 = unknown
  virtual int clock(uint8_t*) { return -4; }  // 8 bytes local time: u16 year, u8 month,day,hour,min,sec,wday
  virtual bool randomBytes(uint8_t*, uint32_t) { return false; }    // false -> binding's fallback RNG
  virtual int deviceId(char*, uint32_t) { return -4; }             // stable printable id; length or err
  virtual int locale(char*, uint32_t) { return -4; }               // BCP47 UI language code, e.g. "en"; length or err

  // ---- button hints ----  the host's own, in its own look and place
  // Height of the band along the bottom of the panel (as it is turned now)
  // where drawButtonHints() draws, in panel pixels. 0 when this device shows
  // no hints: a touch board, no keys, or keys not along the bottom.
  virtual int buttonHintsHeight() { return 0; }
  // Labels for back, confirm, previous and next, each NUL-terminated and
  // printable; "" is no hint for that action. Drawn into `target` (or the
  // screen it stands for) over what the app has drawn so far. `band` is the
  // panel-coordinate band buttonHintsHeight() described.
  virtual void drawButtonHints(freeink::ui::DrawTarget&, const freeink::ui::Rect&, const char* const[4]) {}

  // ---- back button ----  back_button: where the app's back arrow is, in
  // panel pixels, already cut to the safe area; an empty rect clears it. A
  // tap inside is Back (DSN_EV_BACK, never a tap), and stops a blocking call
  // as Back does, until it is cleared or the app ends. 0, or DSN_ERR_*.
  virtual int backButton(const freeink::ui::Rect&) { return -4; }

  // ---- storage (synchronous) ----  return bytes produced, or a DSN_ERR_*
  virtual int fsRead(const char*, uint8_t*, uint32_t) { return -4; }
  // Up to `cap` bytes starting at `offset`; 0 at or past the end of the file.
  virtual int fsReadAt(const char*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int fsWrite(const char*, const uint8_t*, uint32_t) { return -4; }
  virtual int fsList(const char*, char*, uint32_t) { return -4; }
  virtual int fsDelete(const char*) { return -4; }
  virtual int fsAppDir(char*, uint32_t) { return -4; }
  // Store an opaque key for a content path (host-specific key store). `expires`
  // is Unix seconds, 0 = none.
  virtual int keystore(const char*, const uint8_t*, uint32_t, uint32_t) { return -4; }
  // image_convert: the JPEG or PNG at `src` made a 1-bit BMP at `dest` (both
  // checked storage paths, never the same), `height` (2 to 2,048) tall, as
  // the host converts its covers. 0; DSN_ERR_IO when there is no `src`;
  // DSN_ERR_FORMAT for an image it cannot decode (or a BMP it could not
  // write). Nothing is kept at `dest` on an error.
  virtual int imageConvert(const char*, const char*, uint32_t) { return -4; }

  // ---- launcher / home ----  for an app set as the device's home screen
  // Recent books, newline-separated records of "path\ttitle\tauthor\tpercent".
  virtual int recents(char*, uint32_t) { return -4; }
  // A window of up to DSN_SHELF_PAGE_MAX rows, recently opened first, then
  // recently added. The same path never appears in both groups. Uses recents()
  // format with percent set to -1, or a blank line for an unreadable row.
  // Returns bytes of complete lines, zero past the end, or DSN_ERR_*.
  virtual int recentShelf(uint32_t, uint32_t, char*, uint32_t) { return -4; }
  // Saved reading progress for a book: 0-100, or -1 if none.
  virtual int bookProgress(const char*) { return -1; }
  // A book's cover as a 1-bit bitmap scaled to `height`: writes {u16 w, u16 h}
  // then w*h MSB-first bits. Returns bytes written, 0 if the book has no cover,
  // or DSN_ERR_UNAVAILABLE where covers aren't supported (no PSRAM). May be slow
  // the first time (the cover is decoded and cached), so request one per redraw.
  virtual int bookCover(const char*, uint32_t, uint8_t*, uint32_t) { return -4; }

  // ---- crypto (synchronous) ----  return bytes written, or a DSN_ERR_*
  virtual int hash(int, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int aesCbc(int, const uint8_t*, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }  // keyiv = 32 bytes
  virtual int rsaEncrypt(const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int rsaDecrypt(int, const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int rsaSign(int, const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int pkcs12Parse(const uint8_t*, uint32_t, const char*, uint8_t*, uint32_t) { return -4; }

  // ---- board (synchronous) ----
  virtual int backlightSet(int, int) { return -4; }
  virtual int backlightGet() { return -4; }
  virtual int battery() { return -4; }
  virtual int haptic(int, int) { return -4; }
  virtual int accel(uint8_t*) { return -4; }  // 6 bytes: int16 x,y,z milli-g, LE

  // Bring up Wi-Fi by attempting the device's saved networks. Async: returns
  // kPending, then poll() reports 0 (connected) or a DSN_ERR_*. A no-op that
  // returns 0 immediately when already connected.
  virtual int wifiConnectStart() { return -4; }

  // ---- async: Start returns a final code, or kPending (then poll() each tick).
  //            The out buffer passed to Start is filled by the service. ----
  // keygen fills both buffers; its final code packs pubLen << 16 | privLen.
  virtual int keygenStart(uint32_t, uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  // net_request: the app's request, checked by the binding and laid out as
  // "METHOD\0URL\0", then "name\0value\0" for each header, then "\0": the
  // given length covers it all. The method is GET, POST or PUT, the URL has no
  // space or control byte, and each header has a token name and a printable
  // value (its leading blanks dropped), never Host, Connection,
  // Content-Length or Transfer-Encoding, which the HTTP client sets itself.
  // It lives only until netStart returns: copy it.
  virtual int netStart(const char*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  // fetch_to_sd: a GET of the request (laid out as netStart's, its method
  // always GET), saved to the checked storage path `dest`. The bytes saved;
  // DSN_ERR_DENIED for a server's 401 or 403; DSN_ERR_CANCELLED when the
  // reader stopped it (Back, Home): a host lets them, as it does its own
  // downloads; DSN_ERR_TOO_BIG, DSN_ERR_IO. Nothing is kept on an error.
  virtual int fetchStart(const char*, uint32_t, const char*) { return -4; }
  virtual int textInputStart(const char*, char*, uint32_t) { return -4; }
  // Poll the single outstanding async op. Returns kPending or a final code; on a
  // two-output op (keygen) sets the secondary length via the op's own state.
  virtual int poll() { return -4; }

  // ---- XSlate extensions (syscalls 160-191) ----
  virtual uint32_t millisNow() { return 0; }
  virtual bool xsHasTouchSample() { return false; }
  virtual int xsTouchPop(int16_t*, int16_t*, uint16_t*) { return 0; }
  virtual int xsHeaderBand(freeink::ui::DrawTarget&, const freeink::ui::DeviceContext&, const char*) { return -4; }
  virtual int xsDrawText(freeink::ui::DrawTarget&, uint8_t, int16_t, int16_t, int16_t, const char*, uint8_t) {
    return -4;
  }
  virtual int xsMeasureText(uint8_t, const char*) { return -4; }
  virtual int xsUiMetric(uint8_t, uint8_t) { return -4; }
  virtual int xsPreventSleep(bool) { return -4; }
  virtual void xsLog(const char*) {}
  virtual int xsHasPlugin(const char*) { return 0; }
  virtual int xsSetSleepAgenda(const char*, uint32_t) { return -4; }
  virtual int xsFsSize(const char*) { return -4; }
  virtual int xsTextInputStart(const char* prompt, const char*, char* out, uint32_t cap, uint8_t) {
    return textInputStart(prompt, out, cap);
  }
  virtual int xsLinkStart(uint16_t) { return -4; }
  virtual int xsLinkUpdate() { return 0; }
  virtual int xsLinkIsFirst() { return 0; }
  virtual int xsLinkPeerName(char*, uint32_t) { return 0; }
  virtual int xsLinkSend(const uint8_t*, uint32_t) { return 0; }
  virtual int xsLinkRecv(uint8_t*, uint32_t) { return 0; }
  virtual int xsLinkSay(uint8_t) { return 0; }
  virtual int xsLinkTakeSay() { return -1; }
  virtual void xsLinkStop() {}
  virtual int xsWifiRelease() { return -4; }
  virtual int xsWorkerOpen(const char*, uint32_t) { return -4; }
  virtual int xsWorkerSend(const uint8_t*, uint32_t) { return -4; }
  virtual int xsWorkerStep(uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int xsWorkerClose() { return -4; }

#ifdef DESSEN_DESKTOP
  // dsn_describe, a desktop call: an app's report of what it drew in `rect`
  // (panel pixels, already cut to the safe area), `len` bounds-checked bytes,
  // for tests. 0, or DSN_ERR_INVALID for a report the host refuses. Last, and
  // only in a desktop build (every file of it defines DESSEN_DESKTOP), so a
  // firmware's Services has no slot for it.
  virtual int describe(const freeink::ui::Rect&, const uint8_t*, uint32_t) { return 0; }
#endif
};

}  // namespace dessen
