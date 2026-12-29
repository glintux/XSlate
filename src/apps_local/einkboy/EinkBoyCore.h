#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace einkboy {

constexpr int kScreenWidth = 160;
constexpr int kScreenHeight = 144;
constexpr int kMaxScale = 3;
constexpr size_t kRomHeaderSize = 0x150;
constexpr size_t kRomBankBytes = 0x4000;
constexpr size_t kFrameBytes = static_cast<size_t>(kScreenWidth) * static_cast<size_t>(kScreenHeight);

// Active-high joypad bits matching Peanut-GB's JOYPAD_* defines.
constexpr uint8_t kJoypadA = 0x01;
constexpr uint8_t kJoypadB = 0x02;
constexpr uint8_t kJoypadSelect = 0x04;
constexpr uint8_t kJoypadStart = 0x08;
constexpr uint8_t kJoypadRight = 0x10;
constexpr uint8_t kJoypadLeft = 0x20;
constexpr uint8_t kJoypadUp = 0x40;
constexpr uint8_t kJoypadDown = 0x80;

// Selectable actions for physical buttons (Up, Down, Confirm).
// Button::Back is statically bound to Pause/Menu/Exit and is never remapped.
enum class ButtonAction : uint8_t {
  None = 0,
  GbA,
  GbB,
  GbStart,
  GbSelect,
  GbUp,
  GbDown,
  GbLeft,
  GbRight,
  Rotate,
  Count,
};

struct Settings {
  // layout: 0 portrait, 1 landscape.
  uint8_t layout = 0;
  // refresh: 0 FAST (40% DU + PLL 0x0F + diff window),
  //          1 TURBO (25% DU + PLL 0x0F + diff window),
  //          2 STANDARD (stock OTP DU waveform, default SPI),
  //          3 PULSE (ultra-fast per-pixel pulse scan where supported).
  uint8_t refresh = 0;
  uint8_t touchControls = 1;
  uint8_t showGameTitle = 1;
  ButtonAction upAction = ButtonAction::GbA;
  ButtonAction downAction = ButtonAction::GbB;
  ButtonAction confirmAction = ButtonAction::GbStart;
  // ditherMode: 0 STABLE (scroll-invariant block/Bayer dither),
  //             1 SMOOTH (panel-parity / Floyd-Steinberg),
  //             2 1-BPP (high-contrast threshold without checkerboard dither).
  uint8_t ditherMode = 0;
  // autoClean: 0 ON PAUSE, 1 AUTO 60S, 2 SCENE (clean full refresh on major scene transitions).
  uint8_t autoClean = 0;
  // scaleMode: 0 = 3X (480x432), 1 = 2X (320x288).
  uint8_t scaleMode = 0;
  // spiClock: 0 = 20 MHZ, 1 = 40 MHZ (gated to devices supporting 40 MHz game SPI).
  uint8_t spiClock = 0;
};

constexpr size_t kSettingsBinarySize = 16;

struct GameVideoOverrides {
  int8_t refresh = -1;
  int8_t ditherMode = -1;
  int8_t scaleMode = -1;
  int8_t autoClean = -1;
  int8_t spiClock = -1;

  bool isEmpty() const { return refresh < 0 && ditherMode < 0 && scaleMode < 0 && autoClean < 0 && spiClock < 0; }
};

const char* buttonActionLabel(ButtonAction action);
ButtonAction nextButtonAction(ButtonAction action);
uint8_t joypadBitForAction(ButtonAction action);

size_t serializeSettings(const Settings& settings, uint8_t* out, size_t outSize);
bool deserializeSettings(const uint8_t* data, size_t size, Settings& out);

bool detectSceneChange(const uint8_t* prev, const uint8_t* curr, size_t pixelCount, bool isCgbLuminance,
                       uint8_t thresholdPercent = 45);
bool buildVideoOverridePath(std::string_view romPath, char* out, size_t outSize, char* tmpOut, size_t tmpSize);
Settings applyVideoOverrides(const Settings& global, const GameVideoOverrides& overrides);
GameVideoOverrides diffVideoOverrides(const Settings& global, const Settings& effective);
size_t serializeVideoOverrides(const GameVideoOverrides& overrides, char* out, size_t outSize);
bool parseVideoOverrides(std::string_view text, GameVideoOverrides& out);

// Cartridge & ROM metadata helpers.
constexpr size_t kRtcFooterBytes = 48;
constexpr size_t kRtcLegacyFooterBytes = 44;
constexpr size_t kSaveStateRtcBytes = 16;

struct RtcState {
  int64_t lastWallEpoch = 0;
  uint32_t subsecUs = 0;
  bool hasWallAnchor = false;
};

size_t romBankCountFromCode(uint8_t code);
bool isBatteryBackedCartType(uint8_t cartType);
bool isRtcCartType(uint8_t cartType);
bool hasGbcExtension(std::string_view path);
bool hasSupportedRomExtension(std::string_view name);
bool isCgbRom(std::string_view path, uint8_t header143);
bool shouldSkipScanDirectory(const char* name);

void advanceRtcRegisters(uint8_t real5[5], uint64_t seconds);
bool catchUpRtc(RtcState& state, uint8_t real5[5], bool hasWallClock, int64_t nowEpoch, uint32_t frameUs = 16743);
void encodeRtcFooter(const uint8_t real5[5], const uint8_t latched5[5], int64_t wallEpoch, uint8_t out48[48]);
bool decodeRtcFooter(const uint8_t* data, size_t len, uint8_t real5[5], uint8_t latched5[5], int64_t& wallEpochOut);
bool isAcceptedSaveSize(size_t cartRamSize, bool hasRtc, size_t fileSize);

void formatTitleFromPath(std::string_view path, char* out, size_t outSize);
bool buildSavePaths(std::string_view romPath, char* saveOut, size_t saveSize, char* tmpOut, size_t tmpSize,
                    char* bakOut, size_t bakSize);
bool parseLibraryLine(std::string_view line, bool& isFavorite, std::string_view& pathOut);

// Manual save-state slots.
constexpr int kSaveSlotCount = 3;
constexpr size_t kSaveStateHeaderBytes = 40;
constexpr uint32_t kSaveStateVersion = 1;

struct SaveStateHeader {
  uint32_t version = kSaveStateVersion;
  uint32_t coreKind = 0;
  uint32_t romFingerprint = 0;
  uint32_t romSize = 0;
  uint32_t coreStateBytes = 0;
  uint32_t cartRamBytes = 0;
  uint32_t rtcStateBytes = 0;
  uint32_t payloadCrc32 = 0;
  uint32_t flags = 0;
};

uint32_t crc32(const uint8_t* data, size_t len);
uint32_t computeRomFingerprint(const uint8_t* rom, size_t romSize);
size_t serializeSaveStateHeader(const SaveStateHeader& h, uint8_t* out, size_t outSize);
bool deserializeSaveStateHeader(const uint8_t* data, size_t size, SaveStateHeader& out);
void encodeSaveStateRtc(const RtcState& state, uint8_t out16[16]);
void decodeSaveStateRtc(const uint8_t in16[16], RtcState& out);
bool buildSlotPaths(std::string_view romPath, int slot, char* slotOut, size_t slotSize, char* tmpOut, size_t tmpSize);
bool validateSaveState(const uint8_t* blob, size_t blobSize, uint32_t expectedCoreKind, uint32_t expectedRomFingerprint,
                       size_t expectedRomSize, size_t expectedCoreBytes, size_t expectedCartRamBytes,
                       bool expectedHasRtc, SaveStateHeader& headerOut);

// Game area placement in logical renderer coordinates.
struct GameLayout {
  int scale = 3;
  int gameX = 0;
  int gameY = 40;
  int gameW = 480;
  int gameH = 432;
  int titleX = 8;
  int titleY = 10;
};

GameLayout computeGameLayout(int screenW, int screenH, bool portrait, int maxScale = kMaxScale);

// DMG 4-shade dithering helpers (0 = white .. 3 = black).
bool shadeIsBlack(uint8_t shade, int x, int y);
bool drawDmgLandscape(const uint8_t* source, uint8_t* framebuffer, int gameX, int gameY, int gameW, int scale,
                      int panelBytes, int panelW, int panelH, bool stableDither = false, bool thresholdOnly = false);
bool drawDmgPortrait(const uint8_t* source, uint8_t* framebuffer, int gameX, int gameY, int gameW, int gameH, int scale,
                     int panelBytes, int panelW, int panelH, bool stableDither = false, bool thresholdOnly = false);

}  // namespace einkboy
