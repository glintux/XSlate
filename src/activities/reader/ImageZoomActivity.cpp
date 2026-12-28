#include "ImageZoomActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr int kZoomSteps[] = {100, 150, 200, 300};
constexpr int kZoomStepCount = 4;
constexpr size_t kMaxPxcBytes = 256 * 1024;
}  // namespace

ImageZoomActivity::ImageZoomActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string pxcPath)
    : Activity("ImageZoom", renderer, mappedInput), pxcPath_(std::move(pxcPath)) {}

bool ImageZoomActivity::loadPxc() {
  HalFile f;
  if (!Storage.openFileForRead("IMGZ", pxcPath_.c_str(), f)) {
    return false;
  }
  uint16_t w = 0, h = 0;
  if (f.read(&w, 2) != 2 || f.read(&h, 2) != 2 || w == 0 || h == 0) {
    f.close();
    return false;
  }
  const size_t stride = (static_cast<size_t>(w) + 3u) / 4u;
  const size_t need = stride * h;
  if (need == 0 || need > kMaxPxcBytes) {
    f.close();
    return false;
  }
  pixels_.resize(need);
  const int got = f.read(pixels_.data(), need);
  f.close();
  if (got != static_cast<int>(need)) {
    pixels_.clear();
    return false;
  }
  imgW_ = w;
  imgH_ = h;
  return true;
}

void ImageZoomActivity::onEnter() {
  Activity::onEnter();
  loadFailed_ = !loadPxc();
  zoomPct_ = 150;
  panX_ = 0;
  panY_ = 0;
  requestUpdate();
}

void ImageZoomActivity::stepZoom(const int delta) {
  int idx = 0;
  for (int i = 0; i < kZoomStepCount; ++i) {
    if (kZoomSteps[i] == zoomPct_) {
      idx = i;
      break;
    }
  }
  idx = std::clamp(idx + delta, 0, kZoomStepCount - 1);
  if (kZoomSteps[idx] != zoomPct_) {
    zoomPct_ = kZoomSteps[idx];
    requestUpdate();
  }
}

void ImageZoomActivity::panBy(const int dx, const int dy) {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight() - 48;
  const int scaledW = (static_cast<int>(imgW_) * zoomPct_) / 100;
  const int scaledH = (static_cast<int>(imgH_) * zoomPct_) / 100;
  const int maxPanX = std::max(0, (scaledW - sw) / 2);
  const int maxPanY = std::max(0, (scaledH - sh) / 2);
  const int nx = std::clamp(panX_ + dx, -maxPanX, maxPanX);
  const int ny = std::clamp(panY_ + dy, -maxPanY, maxPanY);
  if (nx != panX_ || ny != panY_) {
    panX_ = nx;
    panY_ = ny;
    requestUpdate();
  }
}

void ImageZoomActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    stepZoom(zoomPct_ >= 300 ? -3 : 1);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    panBy(0, -80);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    panBy(0, 80);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    panBy(-80, 0);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    panBy(80, 0);
    return;
  }

  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTouchPressed(tx, ty)) {
    dragging_ = true;
    lastTouchX_ = tx;
    lastTouchY_ = ty;
    return;
  }
  if (dragging_ && mappedInput.isScreenTouchHeld(tx, ty)) {
    const int dx = lastTouchX_ - tx;
    const int dy = lastTouchY_ - ty;
    if (std::abs(dx) >= 24 || std::abs(dy) >= 24) {
      lastTouchX_ = tx;
      lastTouchY_ = ty;
      panBy(dx, dy);
    }
    return;
  }
  if (mappedInput.wasScreenTouchReleased()) {
    dragging_ = false;
  }
}

void ImageZoomActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const int sw = renderer.getScreenWidth();
  const int viewH = renderer.getScreenHeight() - 48;

  if (loadFailed_ || pixels_.empty() || imgW_ == 0 || imgH_ == 0) {
    renderer.drawCenteredText(UI_12_FONT_ID, viewH / 2, "Image unavailable");
  } else {
    const int scaledW = (static_cast<int>(imgW_) * zoomPct_) / 100;
    const int scaledH = (static_cast<int>(imgH_) * zoomPct_) / 100;
    const int originX = (sw - scaledW) / 2 - panX_;
    const int originY = (viewH - scaledH) / 2 - panY_;
    const int stride = (static_cast<int>(imgW_) + 3) / 4;

    const int y0 = std::max(0, originY);
    const int y1 = std::min(viewH, originY + scaledH);
    const int x0 = std::max(0, originX);
    const int x1 = std::min(sw, originX + scaledW);

    for (int dy = y0; dy < y1; ++dy) {
      const int sy = std::clamp(((dy - originY) * 100) / zoomPct_, 0, static_cast<int>(imgH_) - 1);
      const uint8_t* row = pixels_.data() + static_cast<size_t>(sy) * stride;
      for (int dx = x0; dx < x1; ++dx) {
        const int sx = std::clamp(((dx - originX) * 100) / zoomPct_, 0, static_cast<int>(imgW_) - 1);
        const uint8_t v = (row[sx >> 2] >> (6 - (sx & 3) * 2)) & 0x03;
        // 0 = black, 1/2 = gray (Bayer 2x2), 3 = white
        bool black = false;
        if (v == 0) {
          black = true;
        } else if (v == 1) {
          black = (((dx & 1) ^ (dy & 1)) == 0) || ((dx & 1) == 0);
        } else if (v == 2) {
          black = (((dx ^ dy) & 1) == 0) && ((dx & 1) == 0);
        }
        if (black) renderer.drawPixel(dx, dy, true);
      }
    }
  }

  // Bottom zoom bar
  renderer.fillRect(0, viewH, sw, 48, true);
  char label[48];
  std::snprintf(label, sizeof(label), "BACK: Exit   OK: Zoom %d%%   Drag/Arrows: Pan", zoomPct_);
  renderer.drawCenteredText(UI_10_FONT_ID, viewH + 14, label, false);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
