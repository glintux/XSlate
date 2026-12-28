#pragma once

#include <string>
#include <vector>

#include "ImageZoomGeometry.h"
#include "activities/Activity.h"

// Pan & zoom viewer for EPUB illustrations backed directly by XSlate's
// existing 2bpp .pxc cache file (zero extra image decoding pipeline).
// Adapted from CrossInk's ImageZoomActivity / ImageZoomGeometry.
class ImageZoomActivity final : public Activity {
 public:
  explicit ImageZoomActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string pxcPath);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  bool loadPxc();
  void stepZoom(int delta);
  void panBy(int dx, int dy);

  std::string pxcPath_;
  uint16_t imgW_ = 0;
  uint16_t imgH_ = 0;
  std::vector<uint8_t> pixels_;  // 2bpp MSB-first packed, stride = (imgW_ + 3) / 4
  bool loadFailed_ = false;

  int zoomPct_ = 100;  // 100, 150, 200, 300
  int panX_ = 0;
  int panY_ = 0;

  bool dragging_ = false;
  int lastTouchX_ = 0;
  int lastTouchY_ = 0;
};
