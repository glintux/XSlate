#include "EinkBoyCore.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace einkboy {

namespace {

constexpr int kMaxGameRowBytes = 64;

char toLowerAscii(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool endsWithIgnoreCase(const std::string_view text, const std::string_view suffix) {
  if (text.size() < suffix.size()) return false;
  const size_t offset = text.size() - suffix.size();
  for (size_t i = 0; i < suffix.size(); ++i) {
    if (toLowerAscii(text[offset + i]) != toLowerAscii(suffix[i])) return false;
  }
  return true;
}

bool equalsIgnoreCase(const char* a, const char* b) {
  if (!a || !b) return false;
  while (*a && *b) {
    if (toLowerAscii(*a) != toLowerAscii(*b)) return false;
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

ButtonAction sanitizeAction(const uint8_t raw, const ButtonAction fallback) {
  if (raw < static_cast<uint8_t>(ButtonAction::Count)) {
    return static_cast<ButtonAction>(raw);
  }
  return fallback;
}

void gamePatterns(uint8_t (&patterns)[2][4][2], const int scale, const bool alongIsX, const bool thresholdOnly) {
  if (thresholdOnly) {
    const uint8_t solid = static_cast<uint8_t>((1u << scale) - 1u);
    for (int fixed = 0; fixed < 2; ++fixed) {
      for (int shade = 0; shade < 4; ++shade) {
        const uint8_t pat = (shade >= 2) ? solid : 0u;
        patterns[fixed][shade][0] = pat;
        patterns[fixed][shade][1] = pat;
      }
    }
    return;
  }
  for (int fixed = 0; fixed < 2; ++fixed) {
    for (int shade = 0; shade < 4; ++shade) {
      for (int along0 = 0; along0 < 2; ++along0) {
        uint8_t pattern = 0;
        for (int k = 0; k < scale; ++k) {
          const int along = along0 + k;
          const bool black = alongIsX ? shadeIsBlack(static_cast<uint8_t>(shade), along, fixed)
                                      : shadeIsBlack(static_cast<uint8_t>(shade), fixed, along);
          pattern = static_cast<uint8_t>((pattern << 1) | (black ? 1 : 0));
        }
        patterns[fixed][shade][along0] = pattern;
      }
    }
  }
}

void buildGameRow(uint8_t* out, const uint8_t* src, const int step, const int count, const int scale,
                  const uint8_t (&patterns)[4][2], const bool stableDither) {
  if (scale == 3 && (count & 7) == 0) {
    if (stableDither) {
      const uint8_t p0 = patterns[0][0];
      const uint8_t p1 = patterns[1][0];
      const uint8_t p2 = patterns[2][0];
      const uint8_t p3 = patterns[3][0];
      const uint8_t map[4] = {p0, p1, p2, p3};
      for (int g = 0; g < count; g += 8, src += 8 * step) {
        const uint32_t acc =
            (static_cast<uint32_t>(map[src[0] & 0x03]) << 21) | (static_cast<uint32_t>(map[src[step] & 0x03]) << 18) |
            (static_cast<uint32_t>(map[src[2 * step] & 0x03]) << 15) |
            (static_cast<uint32_t>(map[src[3 * step] & 0x03]) << 12) |
            (static_cast<uint32_t>(map[src[4 * step] & 0x03]) << 9) |
            (static_cast<uint32_t>(map[src[5 * step] & 0x03]) << 6) |
            (static_cast<uint32_t>(map[src[6 * step] & 0x03]) << 3) | static_cast<uint32_t>(map[src[7 * step] & 0x03]);
        *out++ = static_cast<uint8_t>(~(acc >> 16));
        *out++ = static_cast<uint8_t>(~(acc >> 8));
        *out++ = static_cast<uint8_t>(~acc);
      }
    } else {
      for (int g = 0; g < count; g += 8, src += 8 * step) {
        const uint32_t acc = (static_cast<uint32_t>(patterns[src[0] & 0x03][0]) << 21) |
                             (static_cast<uint32_t>(patterns[src[step] & 0x03][1]) << 18) |
                             (static_cast<uint32_t>(patterns[src[2 * step] & 0x03][0]) << 15) |
                             (static_cast<uint32_t>(patterns[src[3 * step] & 0x03][1]) << 12) |
                             (static_cast<uint32_t>(patterns[src[4 * step] & 0x03][0]) << 9) |
                             (static_cast<uint32_t>(patterns[src[5 * step] & 0x03][1]) << 6) |
                             (static_cast<uint32_t>(patterns[src[6 * step] & 0x03][0]) << 3) |
                             static_cast<uint32_t>(patterns[src[7 * step] & 0x03][1]);
        *out++ = static_cast<uint8_t>(~(acc >> 16));
        *out++ = static_cast<uint8_t>(~(acc >> 8));
        *out++ = static_cast<uint8_t>(~acc);
      }
    }
    return;
  }

  if (scale == 2 && (count & 3) == 0) {
    const uint8_t p0 = patterns[0][0];
    const uint8_t p1 = patterns[1][0];
    const uint8_t p2 = patterns[2][0];
    const uint8_t p3 = patterns[3][0];
    const uint8_t map[4] = {p0, p1, p2, p3};
    for (int g = 0; g < count; g += 4, src += 4 * step) {
      const uint8_t acc = static_cast<uint8_t>((map[src[0] & 0x03] << 6) | (map[src[step] & 0x03] << 4) |
                                               (map[src[2 * step] & 0x03] << 2) | map[src[3 * step] & 0x03]);
      *out++ = static_cast<uint8_t>(~acc);
    }
    return;
  }

  uint32_t acc = 0;
  int bits = 0;
  for (int g = 0; g < count; ++g) {
    const int phase = stableDither ? 0 : ((g * scale) & 1);
    acc = (acc << scale) | patterns[src[g * step] & 0x03][phase];
    bits += scale;
    if (bits >= 8) {
      bits -= 8;
      *out++ = static_cast<uint8_t>(~(acc >> bits));
      acc &= (1u << bits) - 1u;
    }
  }
}

}  // namespace

const char* buttonActionLabel(const ButtonAction action) {
  switch (action) {
    case ButtonAction::None:
      return "OFF";
    case ButtonAction::GbA:
      return "A";
    case ButtonAction::GbB:
      return "B";
    case ButtonAction::GbStart:
      return "START";
    case ButtonAction::GbSelect:
      return "SELECT";
    case ButtonAction::GbUp:
      return "D-PAD UP";
    case ButtonAction::GbDown:
      return "D-PAD DOWN";
    case ButtonAction::GbLeft:
      return "D-PAD LEFT";
    case ButtonAction::GbRight:
      return "D-PAD RIGHT";
    case ButtonAction::Rotate:
      return "ROTATE";
    case ButtonAction::Count:
      break;
  }
  return "OFF";
}

ButtonAction nextButtonAction(const ButtonAction action) {
  const uint8_t count = static_cast<uint8_t>(ButtonAction::Count);
  const uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(action) + 1U) % count);
  return static_cast<ButtonAction>(next);
}

uint8_t joypadBitForAction(const ButtonAction action) {
  switch (action) {
    case ButtonAction::GbA:
      return kJoypadA;
    case ButtonAction::GbB:
      return kJoypadB;
    case ButtonAction::GbStart:
      return kJoypadStart;
    case ButtonAction::GbSelect:
      return kJoypadSelect;
    case ButtonAction::GbUp:
      return kJoypadUp;
    case ButtonAction::GbDown:
      return kJoypadDown;
    case ButtonAction::GbLeft:
      return kJoypadLeft;
    case ButtonAction::GbRight:
      return kJoypadRight;
    default:
      return 0;
  }
}

size_t serializeSettings(const Settings& settings, uint8_t* out, const size_t outSize) {
  if (!out || outSize < kSettingsBinarySize) return 0;
  std::memset(out, 0, kSettingsBinarySize);
  out[0] = 'E';
  out[1] = 'K';
  out[2] = 'B';
  out[3] = 'S';
  out[4] = 1;
  out[5] = settings.layout <= 1 ? settings.layout : 0;
  out[6] = settings.refresh <= 3 ? settings.refresh : 0;
  out[7] = settings.touchControls ? 1 : 0;
  out[8] = settings.showGameTitle ? 1 : 0;
  out[9] = static_cast<uint8_t>(settings.upAction);
  out[10] = static_cast<uint8_t>(settings.downAction);
  out[11] = static_cast<uint8_t>(settings.confirmAction);
  out[12] = settings.ditherMode <= 2 ? settings.ditherMode : 0;
  out[13] = settings.autoClean <= 2 ? settings.autoClean : 0;
  out[14] = settings.scaleMode <= 1 ? settings.scaleMode : 0;
  out[15] = settings.spiClock <= 1 ? settings.spiClock : 0;
  return kSettingsBinarySize;
}

bool deserializeSettings(const uint8_t* data, const size_t size, Settings& out) {
  if (!data || size < 12) return false;
  if (data[0] != 'E' || data[1] != 'K' || data[2] != 'B' || data[3] != 'S' || data[4] != 1) return false;
  const Settings defaults;
  out.layout = data[5] <= 1 ? data[5] : defaults.layout;
  out.refresh = data[6] <= 3 ? data[6] : defaults.refresh;
  out.touchControls = data[7] <= 1 ? data[7] : defaults.touchControls;
  out.showGameTitle = data[8] <= 1 ? data[8] : defaults.showGameTitle;
  out.upAction = sanitizeAction(data[9], defaults.upAction);
  out.downAction = sanitizeAction(data[10], defaults.downAction);
  out.confirmAction = sanitizeAction(data[11], defaults.confirmAction);
  out.ditherMode = (size >= 13 && data[12] <= 2) ? data[12] : defaults.ditherMode;
  out.autoClean = (size >= 14 && data[13] <= 2) ? data[13] : defaults.autoClean;
  out.scaleMode = (size >= 15 && data[14] <= 1) ? data[14] : defaults.scaleMode;
  out.spiClock = (size >= 16 && data[15] <= 1) ? data[15] : defaults.spiClock;
  return true;
}

bool detectSceneChange(const uint8_t* prev, const uint8_t* curr, const size_t pixelCount, const bool isCgbLuminance,
                       const uint8_t thresholdPercent) {
  if (!prev || !curr || pixelCount == 0 || thresholdPercent == 0) return false;
  const uint64_t pct = thresholdPercent > 100 ? 100ULL : thresholdPercent;
  const uint64_t target = (static_cast<uint64_t>(pixelCount) * pct + 99ULL) / 100ULL;
  uint64_t changed = 0;
  if (isCgbLuminance) {
    for (size_t i = 0; i < pixelCount; ++i) {
      const int diff = static_cast<int>(prev[i]) - static_cast<int>(curr[i]);
      if (diff >= 48 || diff <= -48) {
        if (++changed >= target) return true;
      }
    }
  } else {
    for (size_t i = 0; i < pixelCount; ++i) {
      if ((prev[i] & 0x03U) != (curr[i] & 0x03U)) {
        if (++changed >= target) return true;
      }
    }
  }
  return false;
}

bool buildVideoOverridePath(const std::string_view romPath, char* out, const size_t outSize, char* tmpOut,
                            const size_t tmpSize) {
  if (romPath.empty() || !out || !tmpOut) return false;
  const int nOut = std::snprintf(out, outSize, "%.*s.video", static_cast<int>(romPath.size()), romPath.data());
  const int nTmp = std::snprintf(tmpOut, tmpSize, "%.*s.video.tmp", static_cast<int>(romPath.size()), romPath.data());
  return nOut > 0 && static_cast<size_t>(nOut) < outSize && nTmp > 0 && static_cast<size_t>(nTmp) < tmpSize;
}

Settings applyVideoOverrides(const Settings& global, const GameVideoOverrides& overrides) {
  Settings eff = global;
  if (overrides.refresh >= 0 && overrides.refresh <= 3) eff.refresh = static_cast<uint8_t>(overrides.refresh);
  if (overrides.ditherMode >= 0 && overrides.ditherMode <= 2) {
    eff.ditherMode = static_cast<uint8_t>(overrides.ditherMode);
  }
  if (overrides.scaleMode >= 0 && overrides.scaleMode <= 1) eff.scaleMode = static_cast<uint8_t>(overrides.scaleMode);
  if (overrides.autoClean >= 0 && overrides.autoClean <= 2) eff.autoClean = static_cast<uint8_t>(overrides.autoClean);
  if (overrides.spiClock >= 0 && overrides.spiClock <= 1) eff.spiClock = static_cast<uint8_t>(overrides.spiClock);
  return eff;
}

GameVideoOverrides diffVideoOverrides(const Settings& global, const Settings& effective) {
  GameVideoOverrides out;
  if (effective.refresh != global.refresh) out.refresh = static_cast<int8_t>(effective.refresh);
  if (effective.ditherMode != global.ditherMode) out.ditherMode = static_cast<int8_t>(effective.ditherMode);
  if (effective.scaleMode != global.scaleMode) out.scaleMode = static_cast<int8_t>(effective.scaleMode);
  if (effective.autoClean != global.autoClean) out.autoClean = static_cast<int8_t>(effective.autoClean);
  if (effective.spiClock != global.spiClock) out.spiClock = static_cast<int8_t>(effective.spiClock);
  return out;
}

size_t serializeVideoOverrides(const GameVideoOverrides& overrides, char* out, const size_t outSize) {
  if (!out || outSize == 0) return 0U;
  out[0] = '\0';
  size_t pos = 0;
  auto appendKey = [&](const char* key, const int8_t value) -> bool {
    if (value < 0) return true;
    const int n = std::snprintf(out + pos, outSize - pos, "%s=%d\n", key, static_cast<int>(value));
    if (n <= 0 || static_cast<size_t>(n) >= outSize - pos) return false;
    pos += static_cast<size_t>(n);
    return true;
  };
  if (!appendKey("refresh", overrides.refresh) || !appendKey("dither", overrides.ditherMode) ||
      !appendKey("scale", overrides.scaleMode) || !appendKey("clean", overrides.autoClean) ||
      !appendKey("spi", overrides.spiClock)) {
    return 0U;
  }
  return pos;
}

namespace {
bool parseUintValue(const std::string_view text, const int maxVal, int8_t& out) {
  if (text.empty()) return false;
  int value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + (c - '0');
    if (value > maxVal) return false;
  }
  out = static_cast<int8_t>(value);
  return true;
}
}  // namespace

bool parseVideoOverrides(const std::string_view text, GameVideoOverrides& out) {
  out = GameVideoOverrides{};
  bool parsedAny = false;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(start, end - start);
    start = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line[0] == '#') continue;
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, eq);
    const std::string_view val = line.substr(eq + 1);
    int8_t parsed = -1;
    if (key == "refresh" && parseUintValue(val, 3, parsed)) {
      out.refresh = parsed;
      parsedAny = true;
    } else if (key == "dither" && parseUintValue(val, 2, parsed)) {
      out.ditherMode = parsed;
      parsedAny = true;
    } else if (key == "scale" && parseUintValue(val, 1, parsed)) {
      out.scaleMode = parsed;
      parsedAny = true;
    } else if (key == "clean" && parseUintValue(val, 2, parsed)) {
      out.autoClean = parsed;
      parsedAny = true;
    } else if (key == "spi" && parseUintValue(val, 1, parsed)) {
      out.spiClock = parsed;
      parsedAny = true;
    }
  }
  return parsedAny;
}

size_t romBankCountFromCode(const uint8_t code) {
  if (code > 8) return 0;
  return static_cast<size_t>(2) << code;
}

bool isBatteryBackedCartType(const uint8_t cartType) {
  switch (cartType) {
    case 0x03:  // MBC1 + RAM + BATTERY
    case 0x06:  // MBC2 + BATTERY
    case 0x09:  // ROM + RAM + BATTERY
    case 0x0F:  // MBC3 + TIMER + BATTERY
    case 0x10:  // MBC3 + TIMER + RAM + BATTERY
    case 0x13:  // MBC3 + RAM + BATTERY
    case 0x1B:  // MBC5 + RAM + BATTERY
    case 0x1E:  // MBC7 + RAM + BATTERY
      return true;
    default:
      return false;
  }
}

bool isRtcCartType(const uint8_t cartType) { return cartType == 0x0F || cartType == 0x10; }

namespace {

constexpr uint8_t kRtcRegMask[5] = {0x3FU, 0x3FU, 0x1FU, 0xFFU, 0xC1U};

void writeLe32(uint8_t* out, const uint32_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFFU);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
  out[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
  out[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
}

void writeLe64(uint8_t* out, const uint64_t value) {
  writeLe32(out, static_cast<uint32_t>(value & 0xFFFFFFFFULL));
  writeLe32(out + 4, static_cast<uint32_t>((value >> 32) & 0xFFFFFFFFULL));
}

uint32_t readLe32(const uint8_t* in) {
  return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) | (static_cast<uint32_t>(in[2]) << 16) |
         (static_cast<uint32_t>(in[3]) << 24);
}

uint64_t readLe64(const uint8_t* in) {
  return static_cast<uint64_t>(readLe32(in)) | (static_cast<uint64_t>(readLe32(in + 4)) << 32);
}

}  // namespace

void advanceRtcRegisters(uint8_t real5[5], const uint64_t seconds) {
  if (!real5 || seconds == 0) return;
  if ((real5[4] & 0x40U) != 0) return;

  uint32_t sec = real5[0] & 0x3FU;
  uint32_t min = real5[1] & 0x3FU;
  uint32_t hour = real5[2] & 0x1FU;
  uint32_t days = static_cast<uint32_t>(real5[3]) | (static_cast<uint32_t>(real5[4] & 0x01U) << 8);
  uint8_t highFlags = static_cast<uint8_t>(real5[4] & 0xC0U);

  uint64_t rem = seconds;

  // Step through out-of-range hardware register values (63->0 sec/min, 31->0 hour) before folding.
  while (rem > 0 && sec >= 60U) {
    sec = (sec + 1U) & 0x3FU;
    --rem;
    if (sec == 0U && rem == 0) break;
  }
  if (rem > 0) {
    const uint64_t totalSec = rem + sec;
    sec = static_cast<uint32_t>(totalSec % 60ULL);
    uint64_t carryMin = totalSec / 60ULL;
    while (carryMin > 0 && min >= 60U) {
      min = (min + 1U) & 0x3FU;
      --carryMin;
    }
    const uint64_t totalMin = carryMin + min;
    min = static_cast<uint32_t>(totalMin % 60ULL);
    uint64_t carryHour = totalMin / 60ULL;
    while (carryHour > 0 && hour >= 24U) {
      hour = (hour + 1U) & 0x1FU;
      --carryHour;
    }
    const uint64_t totalHour = carryHour + hour;
    hour = static_cast<uint32_t>(totalHour % 24ULL);
    const uint64_t totalDays = (totalHour / 24ULL) + days;
    if (totalDays >= 512ULL) highFlags |= 0x80U;
    days = static_cast<uint32_t>(totalDays & 0x1FFULL);
  }

  real5[0] = static_cast<uint8_t>(sec);
  real5[1] = static_cast<uint8_t>(min);
  real5[2] = static_cast<uint8_t>(hour);
  real5[3] = static_cast<uint8_t>(days & 0xFFU);
  real5[4] = static_cast<uint8_t>(highFlags | ((days >> 8) & 0x01U));
}

bool catchUpRtc(RtcState& state, uint8_t real5[5], const bool hasWallClock, const int64_t nowEpoch,
                const uint32_t frameUs) {
  if (!real5) return false;
  if (hasWallClock) {
    if (!state.hasWallAnchor) {
      state.lastWallEpoch = nowEpoch;
      state.hasWallAnchor = true;
      return false;
    }
    if (nowEpoch <= state.lastWallEpoch) {
      state.lastWallEpoch = nowEpoch;
      return false;
    }
    const uint64_t delta = static_cast<uint64_t>(nowEpoch - state.lastWallEpoch);
    state.lastWallEpoch = nowEpoch;
    if ((real5[4] & 0x40U) != 0) return false;
    advanceRtcRegisters(real5, delta);
    return true;
  }

  if ((real5[4] & 0x40U) != 0) return false;
  state.subsecUs += frameUs;
  uint64_t secs = 0;
  while (state.subsecUs >= 1000000U) {
    state.subsecUs -= 1000000U;
    ++secs;
  }
  if (secs == 0) return false;
  advanceRtcRegisters(real5, secs);
  return true;
}

void encodeRtcFooter(const uint8_t real5[5], const uint8_t latched5[5], const int64_t wallEpoch, uint8_t out48[48]) {
  if (!out48) return;
  for (size_t i = 0; i < 5; ++i) {
    writeLe32(out48 + i * 4, real5 ? (real5[i] & kRtcRegMask[i]) : 0U);
    writeLe32(out48 + 20 + i * 4, latched5 ? (latched5[i] & kRtcRegMask[i]) : 0U);
  }
  writeLe64(out48 + 40, static_cast<uint64_t>(wallEpoch));
}

bool decodeRtcFooter(const uint8_t* data, const size_t len, uint8_t real5[5], uint8_t latched5[5],
                     int64_t& wallEpochOut) {
  if (!data || !real5 || !latched5) return false;
  if (len != kRtcFooterBytes && len != kRtcLegacyFooterBytes) return false;
  for (size_t i = 0; i < 5; ++i) {
    real5[i] = static_cast<uint8_t>(readLe32(data + i * 4) & kRtcRegMask[i]);
    latched5[i] = static_cast<uint8_t>(readLe32(data + 20 + i * 4) & kRtcRegMask[i]);
  }
  if (len == kRtcFooterBytes) {
    wallEpochOut = static_cast<int64_t>(readLe64(data + 40));
  } else {
    wallEpochOut = static_cast<int64_t>(readLe32(data + 40));
  }
  return true;
}

bool isAcceptedSaveSize(const size_t cartRamSize, const bool hasRtc, const size_t fileSize) {
  if (!hasRtc) return cartRamSize > 0 && fileSize == cartRamSize;
  return fileSize == cartRamSize + kRtcFooterBytes || fileSize == cartRamSize + kRtcLegacyFooterBytes ||
         (cartRamSize > 0 && fileSize == cartRamSize);
}

bool hasGbcExtension(const std::string_view path) { return endsWithIgnoreCase(path, ".gbc"); }

bool hasSupportedRomExtension(const std::string_view name) {
  return endsWithIgnoreCase(name, ".gb") || endsWithIgnoreCase(name, ".gbc");
}

bool isCgbRom(const std::string_view path, const uint8_t header143) {
  return hasGbcExtension(path) || ((header143 & 0x80U) != 0);
}

bool shouldSkipScanDirectory(const char* name) {
  if (!name || !name[0] || name[0] == '.') return true;
  return equalsIgnoreCase(name, "Android") || equalsIgnoreCase(name, "LOST.DIR") ||
         equalsIgnoreCase(name, "System Volume Information") || equalsIgnoreCase(name, "Recycle.Bin");
}

void formatTitleFromPath(const std::string_view path, char* out, const size_t outSize) {
  if (!out || outSize == 0) return;
  const size_t slash = path.find_last_of('/');
  const size_t start = slash == std::string_view::npos ? 0 : slash + 1;
  const size_t dot = path.find_last_of('.');
  const size_t end = (dot != std::string_view::npos && dot > start) ? dot : path.size();
  const size_t len = std::min(outSize - 1, end - start);
  if (len > 0) std::memcpy(out, path.data() + start, len);
  out[len] = '\0';
}

bool buildSavePaths(const std::string_view romPath, char* saveOut, const size_t saveSize, char* tmpOut,
                    const size_t tmpSize, char* bakOut, const size_t bakSize) {
  if (romPath.empty() || !saveOut || !tmpOut || !bakOut) return false;
  const size_t slash = romPath.find_last_of('/');
  const size_t dot = romPath.find_last_of('.');
  const size_t stemEnd =
      (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) ? dot : romPath.size();
  if (stemEnd + 8 >= saveSize || stemEnd + 8 >= tmpSize || stemEnd + 8 >= bakSize) return false;

  const int nSave = std::snprintf(saveOut, saveSize, "%.*s.sav", static_cast<int>(stemEnd), romPath.data());
  const int nTmp = std::snprintf(tmpOut, tmpSize, "%.*s.sav.tmp", static_cast<int>(stemEnd), romPath.data());
  const int nBak = std::snprintf(bakOut, bakSize, "%.*s.sav.bak", static_cast<int>(stemEnd), romPath.data());
  return nSave > 0 && static_cast<size_t>(nSave) < saveSize && nTmp > 0 && static_cast<size_t>(nTmp) < tmpSize &&
         nBak > 0 && static_cast<size_t>(nBak) < bakSize;
}

bool parseLibraryLine(std::string_view line, bool& isFavorite, std::string_view& pathOut) {
  if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
  if (line.size() <= 2 || line[1] != '\t') return false;
  if (line[0] == 'F') {
    isFavorite = true;
  } else if (line[0] == 'R') {
    isFavorite = false;
  } else {
    return false;
  }
  pathOut = line.substr(2);
  return !pathOut.empty();
}

uint32_t crc32(const uint8_t* data, const size_t len) {
  uint32_t crc = 0xFFFFFFFFU;
  if (!data) return 0U;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
    }
  }
  return ~crc;
}

uint32_t computeRomFingerprint(const uint8_t* rom, const size_t romSize) {
  if (!rom || romSize < kRomHeaderSize) return 0U;
  uint8_t buf[0x50 + 4] = {};
  std::memcpy(buf, rom + 0x100, 0x50);
  writeLe32(buf + 0x50, static_cast<uint32_t>(romSize));
  return crc32(buf, sizeof(buf));
}

size_t serializeSaveStateHeader(const SaveStateHeader& h, uint8_t* out, const size_t outSize) {
  if (!out || outSize < kSaveStateHeaderBytes) return 0U;
  out[0] = 'E';
  out[1] = 'K';
  out[2] = 'S';
  out[3] = 'T';
  writeLe32(out + 4, h.version);
  writeLe32(out + 8, h.coreKind);
  writeLe32(out + 12, h.romFingerprint);
  writeLe32(out + 16, h.romSize);
  writeLe32(out + 20, h.coreStateBytes);
  writeLe32(out + 24, h.cartRamBytes);
  writeLe32(out + 28, h.rtcStateBytes);
  writeLe32(out + 32, h.payloadCrc32);
  writeLe32(out + 36, h.flags);
  return kSaveStateHeaderBytes;
}

bool deserializeSaveStateHeader(const uint8_t* data, const size_t size, SaveStateHeader& out) {
  if (!data || size < kSaveStateHeaderBytes) return false;
  if (data[0] != 'E' || data[1] != 'K' || data[2] != 'S' || data[3] != 'T') return false;
  out.version = readLe32(data + 4);
  out.coreKind = readLe32(data + 8);
  out.romFingerprint = readLe32(data + 12);
  out.romSize = readLe32(data + 16);
  out.coreStateBytes = readLe32(data + 20);
  out.cartRamBytes = readLe32(data + 24);
  out.rtcStateBytes = readLe32(data + 28);
  out.payloadCrc32 = readLe32(data + 32);
  out.flags = readLe32(data + 36);
  return true;
}

void encodeSaveStateRtc(const RtcState& state, uint8_t out16[16]) {
  if (!out16) return;
  std::memset(out16, 0, kSaveStateRtcBytes);
  writeLe64(out16, static_cast<uint64_t>(state.lastWallEpoch));
  writeLe32(out16 + 8, state.subsecUs);
  out16[12] = state.hasWallAnchor ? 1U : 0U;
}

void decodeSaveStateRtc(const uint8_t in16[16], RtcState& out) {
  if (!in16) return;
  out.lastWallEpoch = static_cast<int64_t>(readLe64(in16));
  out.subsecUs = readLe32(in16 + 8);
  out.hasWallAnchor = (in16[12] != 0U);
}

bool buildSlotPaths(const std::string_view romPath, const int slot, char* slotOut, const size_t slotSize, char* tmpOut,
                    const size_t tmpSize) {
  if (romPath.empty() || slot < 1 || slot > kSaveSlotCount || !slotOut || !tmpOut) return false;
  const size_t slash = romPath.find_last_of('/');
  const size_t dot = romPath.find_last_of('.');
  const size_t stemEnd =
      (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) ? dot : romPath.size();
  if (stemEnd + 8 >= slotSize || stemEnd + 8 >= tmpSize) return false;
  const int nSlot = std::snprintf(slotOut, slotSize, "%.*s.st%d", static_cast<int>(stemEnd), romPath.data(), slot);
  const int nTmp = std::snprintf(tmpOut, tmpSize, "%.*s.st%d.tmp", static_cast<int>(stemEnd), romPath.data(), slot);
  return nSlot > 0 && static_cast<size_t>(nSlot) < slotSize && nTmp > 0 && static_cast<size_t>(nTmp) < tmpSize;
}

bool validateSaveState(const uint8_t* blob, const size_t blobSize, const uint32_t expectedCoreKind,
                       const uint32_t expectedRomFingerprint, const size_t expectedRomSize,
                       const size_t expectedCoreBytes, const size_t expectedCartRamBytes, const bool expectedHasRtc,
                       SaveStateHeader& headerOut) {
  if (!blob || blobSize < kSaveStateHeaderBytes) return false;
  if (!deserializeSaveStateHeader(blob, blobSize, headerOut)) return false;
  const uint32_t expectedRtcBytes = expectedHasRtc ? static_cast<uint32_t>(kSaveStateRtcBytes) : 0U;
  if (headerOut.version != kSaveStateVersion || headerOut.coreKind != expectedCoreKind ||
      headerOut.romFingerprint != expectedRomFingerprint ||
      headerOut.romSize != static_cast<uint32_t>(expectedRomSize) ||
      headerOut.coreStateBytes != static_cast<uint32_t>(expectedCoreBytes) ||
      headerOut.cartRamBytes != static_cast<uint32_t>(expectedCartRamBytes) ||
      headerOut.rtcStateBytes != expectedRtcBytes) {
    return false;
  }
  const size_t payloadBytes = expectedCoreBytes + expectedCartRamBytes + expectedRtcBytes;
  if (blobSize != kSaveStateHeaderBytes + payloadBytes) return false;
  return crc32(blob + kSaveStateHeaderBytes, payloadBytes) == headerOut.payloadCrc32;
}

GameLayout computeGameLayout(const int screenW, const int screenH, const bool portrait, const int maxScale) {
  const int capScale = std::max(1, std::min(kMaxScale, maxScale));
  GameLayout out;
  if (portrait) {
    out.scale = std::max(1, std::min(capScale, screenW / kScreenWidth));
    out.gameW = kScreenWidth * out.scale;
    out.gameH = kScreenHeight * out.scale;
    out.gameX = std::max(0, (screenW - out.gameW) / 2);
    out.gameY = 40;
    if (out.gameY + out.gameH > screenH) {
      out.gameY = std::max(0, ((screenH - out.gameH) / 2) & ~7);
    }
    out.titleX = 8;
    out.titleY = 10;
    return out;
  }

  const int availH = std::max(kScreenHeight, screenH - 48);
  out.scale = std::max(1, std::min({capScale, std::max(kScreenWidth, screenW) / kScreenWidth, availH / kScreenHeight}));
  out.gameW = kScreenWidth * out.scale;
  out.gameH = kScreenHeight * out.scale;
  out.gameX = std::max(0, ((screenW - out.gameW) / 2) & ~7);
  out.gameY = std::max(0, (screenH - out.gameH) / 2);
  out.titleX = 8;
  out.titleY = 18;
  return out;
}

bool shadeIsBlack(const uint8_t shade, const int x, const int y) {
  switch (shade) {
    case 3:
      return true;
    case 2:
      return ((x ^ y) & 1) == 0 || (x & 1) == 0;
    case 1:
      return (x & 1) == 0 && (y & 1) == 0;
    default:
      return false;
  }
}

bool drawDmgLandscape(const uint8_t* source, uint8_t* framebuffer, const int gameX, const int gameY, const int gameW,
                      const int scale, const int panelBytes, const int panelW, const int panelH,
                      const bool stableDither, const bool thresholdOnly) {
  const int gameH = kScreenHeight * scale;
  const int rowBytes = gameW / 8;
  if (!source || !framebuffer || scale < 1 || scale > kMaxScale || panelBytes <= 0 || panelW <= 0 || panelH <= 0 ||
      gameX < 0 || gameY < 0 || (gameX & 7) != 0 || (gameW & 7) != 0 || gameX + gameW > panelW ||
      gameY + gameH > panelH || rowBytes > kMaxGameRowBytes) {
    return false;
  }
  uint8_t patterns[2][4][2];
  gamePatterns(patterns, scale, /*alongIsX=*/true, thresholdOnly);
  uint8_t rows[2][kMaxGameRowBytes];
  const bool ditherRowStable = stableDither || thresholdOnly;
  const int parities = thresholdOnly ? 1 : 2;
  for (int gy = 0; gy < kScreenHeight; ++gy) {
    const uint8_t* line = source + gy * kScreenWidth;
    for (int parity = 0; parity < parities; ++parity) {
      buildGameRow(rows[parity], line, 1, kScreenWidth, scale, patterns[parity], ditherRowStable);
    }
    for (int sy = 0; sy < scale; ++sy) {
      const int panelY = gy * scale + sy;
      const int rowParity = thresholdOnly ? 0 : (stableDither ? (sy & 1) : (panelY & 1));
      uint8_t* out = framebuffer + static_cast<size_t>(gameY + panelY) * static_cast<size_t>(panelBytes) + (gameX >> 3);
      std::memcpy(out, rows[rowParity], static_cast<size_t>(rowBytes));
    }
  }
  return true;
}

bool drawDmgPortrait(const uint8_t* source, uint8_t* framebuffer, const int gameX, const int gameY, const int gameW,
                     const int gameH, const int scale, const int panelBytes, const int panelW, const int panelH,
                     const bool stableDither, const bool thresholdOnly) {
  const int rowBytes = gameH / 8;
  if (!source || !framebuffer || scale < 1 || scale > kMaxScale || panelBytes <= 0 || panelW <= 0 || panelH <= 0 ||
      gameX < 0 || gameY < 0 || (gameY & 7) != 0 || (gameH & 7) != 0 || gameX + gameW > panelH ||
      gameY + gameH > panelW || rowBytes > kMaxGameRowBytes) {
    return false;
  }
  uint8_t patterns[2][4][2];
  gamePatterns(patterns, scale, /*alongIsX=*/false, thresholdOnly);
  uint8_t rows[2][kMaxGameRowBytes];
  const bool colRowStable = stableDither || thresholdOnly;
  const int parities = thresholdOnly ? 1 : 2;
  // Tile across 32-byte column blocks (one PSRAM cache line per row) so all 144 rows stay warm in DCache.
  for (int gxBlock = 0; gxBlock < kScreenWidth; gxBlock += 32) {
    const int gxEnd = std::min(kScreenWidth, gxBlock + 32);
    for (int gx = gxBlock; gx < gxEnd; ++gx) {
      for (int parity = 0; parity < parities; ++parity) {
        buildGameRow(rows[parity], source + gx, kScreenWidth, kScreenHeight, scale, patterns[parity], colRowStable);
      }
      for (int sx = 0; sx < scale; ++sx) {
        const int dstX = gx * scale + sx;
        const int colParity = thresholdOnly ? 0 : (stableDither ? (sx & 1) : (dstX & 1));
        uint8_t* out = framebuffer +
                       static_cast<size_t>(panelH - 1 - (gameX + dstX)) * static_cast<size_t>(panelBytes) +
                       (gameY >> 3);
        std::memcpy(out, rows[colParity], static_cast<size_t>(rowBytes));
      }
    }
  }
  return true;
}

}  // namespace einkboy
