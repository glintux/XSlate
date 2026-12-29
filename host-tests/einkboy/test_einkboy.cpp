#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "CgbDither.h"
#include "EinkBoyCore.h"
#include "walnut_cgb_port.h"

extern "C" {
#define PEANUT_GB_IS_LITTLE_ENDIAN 1
#define ENABLE_SOUND 0
#define ENABLE_LCD 1
#define PEANUT_GB_HEADER_ONLY
#include <peanut_gb.h>
#undef PEANUT_GB_HEADER_ONLY
}

namespace {

int gChecks = 0;
int gFailed = 0;

void check(const bool ok, const char* label, const int line) {
  ++gChecks;
  if (!ok) {
    ++gFailed;
    std::printf("FAIL einkboy (%d): %s\n", line, label);
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

// Constructs a minimal valid 32KB DMG or CGB ROM with proper Nintendo logo checksum and global checksum.
std::vector<uint8_t> makeTestRom(const char* title, const bool cgb) {
  std::vector<uint8_t> rom(32768, 0x00);
  // 0x100: NOP; JR -2 (infinite idle loop after PC=0x100).
  rom[0x100] = 0x00;
  rom[0x101] = 0x18;
  rom[0x102] = 0xFE;

  // Nintendo logo bytes required by some loaders.
  static constexpr uint8_t kLogo[48] = {
      0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B, 0x03, 0x73, 0x00, 0x83, 0x00, 0x0C, 0x00, 0x0D,
      0x00, 0x08, 0x11, 0x1F, 0x88, 0x89, 0x00, 0x0E, 0xDC, 0xCC, 0x6E, 0xE6, 0xDD, 0xDD, 0xD9, 0x99,
      0xBB, 0xBB, 0x67, 0x63, 0x6E, 0x0E, 0xEC, 0xCC, 0xDD, 0xDC, 0x99, 0x9F, 0xBB, 0xB9, 0x33, 0x3E,
  };
  std::memcpy(&rom[0x104], kLogo, sizeof(kLogo));

  for (size_t i = 0; i < 15 && title && title[i]; ++i) {
    rom[0x134 + i] = static_cast<uint8_t>(title[i]);
  }
  rom[0x143] = cgb ? 0x80 : 0x00;
  rom[0x147] = 0x03;  // MBC1 + RAM + BATTERY
  rom[0x148] = 0x00;  // 32KB (2 banks)
  rom[0x149] = 0x02;  // 8KB RAM

  uint8_t headerSum = 0;
  for (size_t addr = 0x134; addr <= 0x14C; ++addr) {
    headerSum = static_cast<uint8_t>(headerSum - rom[addr] - 1);
  }
  rom[0x14D] = headerSum;
  return rom;
}

struct PeanutBridge {
  const uint8_t* rom = nullptr;
  size_t romSize = 0;
  std::vector<uint8_t> cartRam;
  std::vector<uint8_t> fb;
  int linesDrawn = 0;
  bool fatalCalled = false;
};

uint8_t pRomRead(struct gb_s* gb, const uint_fast32_t addr) {
  auto* b = static_cast<PeanutBridge*>(gb->direct.priv);
  return (b && addr < b->romSize) ? b->rom[addr] : 0xFF;
}

uint8_t pRamRead(struct gb_s* gb, const uint_fast32_t addr) {
  auto* b = static_cast<PeanutBridge*>(gb->direct.priv);
  return (b && addr < b->cartRam.size()) ? b->cartRam[addr] : 0xFF;
}

void pRamWrite(struct gb_s* gb, const uint_fast32_t addr, const uint8_t v) {
  auto* b = static_cast<PeanutBridge*>(gb->direct.priv);
  if (b && addr < b->cartRam.size()) b->cartRam[addr] = v;
}

void pDrawLine(struct gb_s* gb, const uint8_t* pixels, const uint_fast8_t line) {
  auto* b = static_cast<PeanutBridge*>(gb->direct.priv);
  if (!b || line >= einkboy::kScreenHeight) return;
  std::memcpy(&b->fb[static_cast<size_t>(line) * einkboy::kScreenWidth], pixels, einkboy::kScreenWidth);
  ++b->linesDrawn;
}

void pError(struct gb_s* gb, const enum gb_error_e, const uint16_t) {
  auto* b = static_cast<PeanutBridge*>(gb->direct.priv);
  if (b) b->fatalCalled = true;
}

struct WalnutBridge {
  int linesDrawn = 0;
  bool fatalCalled = false;
  std::vector<uint8_t> fb;
};

void wDrawLine(void* user, const uint8_t* lum, const uint_fast8_t line) {
  auto* b = static_cast<WalnutBridge*>(user);
  if (!b || line >= einkboy::kScreenHeight) return;
  std::memcpy(&b->fb[static_cast<size_t>(line) * einkboy::kScreenWidth], lum, einkboy::kScreenWidth);
  ++b->linesDrawn;
}

void wFatal(void* user, int, uint16_t) {
  auto* b = static_cast<WalnutBridge*>(user);
  if (b) b->fatalCalled = true;
}

void testCoreHelpers() {
  using namespace einkboy;

  CHECK(romBankCountFromCode(0) == 2);
  CHECK(romBankCountFromCode(8) == 512);
  CHECK(romBankCountFromCode(9) == 0);

  CHECK(isBatteryBackedCartType(0x03));
  CHECK(isBatteryBackedCartType(0x1B));
  CHECK(!isBatteryBackedCartType(0x00));
  CHECK(!isBatteryBackedCartType(0x01));

  CHECK(hasSupportedRomExtension("tetris.gb"));
  CHECK(hasSupportedRomExtension("Zelda.GBC"));
  CHECK(!hasSupportedRomExtension("readme.txt"));
  CHECK(hasGbcExtension("poke.GBC"));
  CHECK(isCgbRom("game.gb", 0x80));
  CHECK(!isCgbRom("game.gb", 0x00));

  CHECK(shouldSkipScanDirectory("."));
  CHECK(shouldSkipScanDirectory(".crosspoint"));
  CHECK(shouldSkipScanDirectory("Android"));
  CHECK(!shouldSkipScanDirectory("ROMS"));

  char title[32] = {};
  formatTitleFromPath("/roms/gb/Links Awakening.gb", title, sizeof(title));
  CHECK(std::strcmp(title, "Links Awakening") == 0);

  char sav[128] = {}, tmp[128] = {}, bak[128] = {};
  CHECK(buildSavePaths("/roms/Pokemon Red.gb", sav, sizeof(sav), tmp, sizeof(tmp), bak, sizeof(bak)));
  CHECK(std::strcmp(sav, "/roms/Pokemon Red.sav") == 0);
  CHECK(std::strcmp(tmp, "/roms/Pokemon Red.sav.tmp") == 0);
  CHECK(std::strcmp(bak, "/roms/Pokemon Red.sav.bak") == 0);

  bool fav = false;
  std::string_view p;
  CHECK(parseLibraryLine("F\t/roms/tetris.gb\r", fav, p) && fav && p == "/roms/tetris.gb");
  CHECK(parseLibraryLine("R\t/roms/zelda.gbc", fav, p) && !fav && p == "/roms/zelda.gbc");
  CHECK(!parseLibraryLine("X\t/roms/bad.gb", fav, p));
}

void testSettingsAndButtons() {
  using namespace einkboy;

  Settings s;
  s.layout = 1;
  s.refresh = 3;
  s.touchControls = 0;
  s.showGameTitle = 0;
  s.upAction = ButtonAction::GbStart;
  s.downAction = ButtonAction::Rotate;
  s.confirmAction = ButtonAction::GbB;
  s.ditherMode = 2;
  s.autoClean = 1;
  s.scaleMode = 1;
  s.spiClock = 1;

  uint8_t buf[kSettingsBinarySize] = {};
  CHECK(serializeSettings(s, buf, sizeof(buf)) == kSettingsBinarySize);

  Settings decoded;
  CHECK(deserializeSettings(buf, sizeof(buf), decoded));
  CHECK(decoded.layout == 1);
  CHECK(decoded.refresh == 3);
  CHECK(decoded.touchControls == 0);
  CHECK(decoded.showGameTitle == 0);
  CHECK(decoded.upAction == ButtonAction::GbStart);
  CHECK(decoded.downAction == ButtonAction::Rotate);
  CHECK(decoded.confirmAction == ButtonAction::GbB);
  CHECK(decoded.ditherMode == 2);
  CHECK(decoded.autoClean == 1);
  CHECK(decoded.scaleMode == 1);
  CHECK(decoded.spiClock == 1);

  // Out-of-range button action falls back cleanly without UB.
  buf[9] = 250;
  CHECK(deserializeSettings(buf, sizeof(buf), decoded));
  CHECK(decoded.upAction == Settings{}.upAction);

  buf[0] = 'X';
  CHECK(!deserializeSettings(buf, sizeof(buf), decoded));

  CHECK(joypadBitForAction(ButtonAction::GbA) == kJoypadA);
  CHECK(joypadBitForAction(ButtonAction::Rotate) == 0);
  CHECK(std::strcmp(buttonActionLabel(ButtonAction::GbSelect), "SELECT") == 0);
  CHECK(nextButtonAction(ButtonAction::Rotate) == ButtonAction::None);
}

void testLayoutAndDither() {
  using namespace einkboy;

  const GameLayout port = computeGameLayout(480, 800, true);
  CHECK(port.scale == 3 && port.gameW == 480 && port.gameH == 432);
  CHECK((port.gameY & 7) == 0);

  const GameLayout land = computeGameLayout(800, 480, false);
  CHECK(land.scale == 3 && land.gameW == 480 && land.gameH == 432);
  CHECK((land.gameX & 7) == 0);

  // DMG dithering fills framebuffer cleanly without out-of-bounds writes.
  std::vector<uint8_t> src(kFrameBytes, 3);  // shade 3 = black -> bits should become 0
  std::vector<uint8_t> panel(100 * 480, 0xFF);
  CHECK(drawDmgLandscape(src.data(), panel.data(), land.gameX, land.gameY, land.gameW, land.scale, 100, 800, 480));
  CHECK(panel[static_cast<size_t>(land.gameY) * 100 + (land.gameX >> 3)] == 0x00);

  std::fill(panel.begin(), panel.end(), 0xFF);
  CHECK(drawDmgPortrait(src.data(), panel.data(), port.gameX, port.gameY, port.gameW, port.gameH, port.scale, 100, 800,
                        480));
  CHECK(panel[static_cast<size_t>(480 - 1 - port.gameX) * 100 + (port.gameY >> 3)] == 0x00);

  // Reject unaligned DMG blit.
  CHECK(!drawDmgLandscape(src.data(), panel.data(), 3, land.gameY, land.gameW, land.scale, 100, 800, 480));

  // CgbDither: all-black luminance produces all-0 bits; all-white produces all-1 bits.
  std::vector<uint8_t> lumBlack(kFrameBytes, 0);
  std::fill(panel.begin(), panel.end(), 0xFF);
  CHECK(cgbdither::cgbDitherFrame(lumBlack.data(), panel.data(), land.gameX, land.gameY, land.scale, 100, 480, false));
  CHECK(panel[static_cast<size_t>(land.gameY) * 100 + (land.gameX >> 3)] == 0x00);

  std::fill(panel.begin(), panel.end(), 0xFF);
  CHECK(cgbdither::cgbDitherFrame(lumBlack.data(), panel.data(), port.gameX, port.gameY, port.scale, 100, 480, true));
  CHECK(panel[static_cast<size_t>(480 - 1 - port.gameX) * 100 + (port.gameY >> 3)] == 0x00);

  // Scroll-stable DMG dithering: shifting a sprite by 1 game pixel across a grey
  // background leaves the background bytes outside the sprite bit-identical.
  std::vector<uint8_t> dmgA(kFrameBytes, 1);  // uniform light grey background
  std::vector<uint8_t> dmgB(kFrameBytes, 1);
  dmgA[10 * kScreenWidth + 10] = 3;
  dmgB[10 * kScreenWidth + 11] = 3;
  std::vector<uint8_t> panelA(100 * 480, 0xFF);
  std::vector<uint8_t> panelB(100 * 480, 0xFF);
  CHECK(drawDmgLandscape(dmgA.data(), panelA.data(), land.gameX, land.gameY, land.gameW, land.scale, 100, 800, 480,
                         /*stableDither=*/true));
  CHECK(drawDmgLandscape(dmgB.data(), panelB.data(), land.gameX, land.gameY, land.gameW, land.scale, 100, 800, 480,
                         /*stableDither=*/true));
  // Far right of the same row is completely unaffected.
  const size_t checkRowOffset = static_cast<size_t>(land.gameY + 10 * land.scale) * 100 + (land.gameX >> 3) + 30;
  CHECK(std::memcmp(&panelA[checkRowOffset], &panelB[checkRowOffset], 20) == 0);

  // Scroll-stable Ordered Bayer CGB dithering: changing one pixel on a grey
  // background stays strictly local (no error-diffusion wake across the row).
  std::vector<uint8_t> cgbA(kFrameBytes, 128);
  std::vector<uint8_t> cgbB(kFrameBytes, 128);
  cgbA[20 * kScreenWidth + 8] = 0;
  cgbB[20 * kScreenWidth + 9] = 0;
  std::fill(panelA.begin(), panelA.end(), 0xFF);
  std::fill(panelB.begin(), panelB.end(), 0xFF);
  CHECK(cgbdither::cgbDitherFrame(cgbA.data(), panelA.data(), land.gameX, land.gameY, land.scale, 100, 480, false,
                                  /*orderedDither=*/true));
  CHECK(cgbdither::cgbDitherFrame(cgbB.data(), panelB.data(), land.gameX, land.gameY, land.scale, 100, 480, false,
                                  /*orderedDither=*/true));
  const size_t cgbTailOffset = static_cast<size_t>(land.gameY + 20 * land.scale) * 100 + (land.gameX >> 3) + 20;
  CHECK(std::memcmp(&panelA[cgbTailOffset], &panelB[cgbTailOffset], 30) == 0);

  // 2X scale layout and high-contrast 1-BPP threshold mode (DMG & CGB).
  const GameLayout port2x = computeGameLayout(480, 800, true, 2);
  const GameLayout land2x = computeGameLayout(800, 480, false, 2);
  CHECK(port2x.scale == 2 && port2x.gameW == 320 && port2x.gameH == 288 && (port2x.gameY & 7) == 0);
  CHECK(land2x.scale == 2 && land2x.gameW == 320 && land2x.gameH == 288 && (land2x.gameX & 7) == 0);

  // DMG 1-BPP: shade 1 -> solid white (0xFF), shade 2 -> solid black (0x00).
  std::vector<uint8_t> dmgLight(kFrameBytes, 1);
  std::vector<uint8_t> dmgDark(kFrameBytes, 2);
  std::fill(panelA.begin(), panelA.end(), 0x00);
  std::fill(panelB.begin(), panelB.end(), 0xFF);
  CHECK(drawDmgPortrait(dmgLight.data(), panelA.data(), port2x.gameX, port2x.gameY, port2x.gameW, port2x.gameH,
                        port2x.scale, 100, 800, 480, /*stableDither=*/false, /*thresholdOnly=*/true));
  CHECK(drawDmgLandscape(dmgDark.data(), panelB.data(), land2x.gameX, land2x.gameY, land2x.gameW, land2x.scale, 100,
                         800, 480, /*stableDither=*/false, /*thresholdOnly=*/true));
  CHECK(panelA[static_cast<size_t>(480 - 1 - port2x.gameX) * 100 + (port2x.gameY >> 3)] == 0xFF);
  CHECK(panelB[static_cast<size_t>(land2x.gameY) * 100 + (land2x.gameX >> 3)] == 0x00);

  // CGB 1-BPP: lum 128 -> solid white (0xFF), lum 127 -> solid black (0x00).
  std::vector<uint8_t> cgbWhite(kFrameBytes, 128);
  std::vector<uint8_t> cgbBlack(kFrameBytes, 127);
  std::fill(panelA.begin(), panelA.end(), 0x00);
  std::fill(panelB.begin(), panelB.end(), 0xFF);
  CHECK(cgbdither::cgbDitherFrame(cgbWhite.data(), panelA.data(), port.gameX, port.gameY, port.scale, 100, 480, true,
                                  /*orderedDither=*/false, /*thresholdOnly=*/true));
  CHECK(cgbdither::cgbDitherFrame(cgbBlack.data(), panelB.data(), land.gameX, land.gameY, land.scale, 100, 480, false,
                                  /*orderedDither=*/false, /*thresholdOnly=*/true));
  CHECK(panelA[static_cast<size_t>(480 - 1 - port.gameX) * 100 + (port.gameY >> 3)] == 0xFF);
  CHECK(panelB[static_cast<size_t>(land.gameY) * 100 + (land.gameX >> 3)] == 0x00);
}

void testEmulatorSmoke() {
  // Peanut-GB smoke test.
  const std::vector<uint8_t> dmgRom = makeTestRom("EINKTEST", false);
  PeanutBridge pb;
  pb.rom = dmgRom.data();
  pb.romSize = dmgRom.size();
  pb.cartRam.resize(8192, 0);
  pb.fb.resize(einkboy::kFrameBytes, 0);

  gb_s gb = {};
  const enum gb_init_error_e initRes = gb_init(&gb, pRomRead, pRamRead, pRamWrite, pError, &pb);
  CHECK(initRes == GB_INIT_NO_ERROR);
  gb_init_lcd(&gb, pDrawLine);
  gb_run_frame(&gb);  // Frame 0 finishes initial VBLANK-mode scanline setup.
  pb.linesDrawn = 0;
  gb_run_frame(&gb);
  CHECK(!pb.fatalCalled);
  CHECK(pb.linesDrawn == einkboy::kScreenHeight);

  char romTitle[17] = {};
  gb_get_rom_name(&gb, romTitle);
  CHECK(std::strcmp(romTitle, "EINKTEST") == 0);

  // Walnut-CGB smoke test (with both draw_lines=1 and draw_lines=0).
  const std::vector<uint8_t> cgbRom = makeTestRom("CGBTEST", true);
  WalnutBridge wb;
  wb.fb.resize(einkboy::kFrameBytes, 0);
  int walnutInit = -99;
  WalnutCgbContext* ctx = walnut_cgb_create(cgbRom.data(), cgbRom.size(), wDrawLine, wFatal, &wb, &walnutInit);
  CHECK(ctx != nullptr && walnutInit == WALNUT_CGB_INIT_NO_ERROR);
  if (ctx) {
    CHECK(walnut_cgb_save_size(ctx) == 8192);
    walnut_cgb_run_frame_ex(ctx, 1);  // Warm up initial scanline after reset.
    wb.linesDrawn = 0;
    walnut_cgb_run_frame_ex(ctx, 1);
    CHECK(wb.linesDrawn == einkboy::kScreenHeight);
    wb.linesDrawn = 0;
    walnut_cgb_run_frame_ex(ctx, 0);
    CHECK(wb.linesDrawn == 0);
    CHECK(walnut_cgb_has_fatal_error(ctx) == 0);

    char cgbTitle[17] = {};
    walnut_cgb_get_rom_name(ctx, cgbTitle);
    CHECK(std::strcmp(cgbTitle, "CGBTEST") == 0);
    walnut_cgb_destroy(ctx);
  }

  // Test Walnut-CGB fatal error unwinding without aborting/restarting.
  std::vector<uint8_t> badRom = makeTestRom("BADOP", true);
  badRom[0x100] = 0xDD;  // Undefined Game Boy opcode triggers GB_INVALID_OPCODE.
  WalnutBridge badWb;
  badWb.fb.resize(einkboy::kFrameBytes, 0);
  int badInit = -99;
  WalnutCgbContext* badCtx = walnut_cgb_create(badRom.data(), badRom.size(), wDrawLine, wFatal, &badWb, &badInit);
  CHECK(badCtx != nullptr);
  if (badCtx) {
    walnut_cgb_run_frame_ex(badCtx, 1);
    CHECK(badWb.fatalCalled);
    CHECK(walnut_cgb_has_fatal_error(badCtx) != 0);
    walnut_cgb_destroy(badCtx);
  }
}

std::vector<uint8_t> makeCartRom(const char* title, const bool cgb, const uint8_t cartType, const uint8_t ramCode,
                                 const std::vector<uint8_t>& program) {
  std::vector<uint8_t> rom = makeTestRom(title, cgb);
  rom[0x147] = cartType;
  rom[0x149] = ramCode;
  if (!program.empty() && 0x200 + program.size() <= rom.size()) {
    rom[0x100] = 0xC3;  // JP 0x0200 (keep cartridge header at 0x104..0x14F intact)
    rom[0x101] = 0x00;
    rom[0x102] = 0x02;
    std::memcpy(&rom[0x200], program.data(), program.size());
  }
  uint8_t headerSum = 0;
  for (size_t addr = 0x134; addr <= 0x14C; ++addr) {
    headerSum = static_cast<uint8_t>(headerSum - rom[addr] - 1);
  }
  rom[0x14D] = headerSum;
  return rom;
}

void testMbc3RtcAndBounds() {
  using namespace einkboy;

  CHECK(isRtcCartType(0x0F));
  CHECK(isRtcCartType(0x10));
  CHECK(!isRtcCartType(0x13));
  CHECK(!isRtcCartType(0x03));

  // Normal rollover across sec/min/hour/day and sticky day-carry bit.
  uint8_t r[5] = {59, 59, 23, 0xFF, 0x01};
  advanceRtcRegisters(r, 1);
  CHECK(r[0] == 0 && r[1] == 0 && r[2] == 0 && r[3] == 0 && r[4] == 0x80);
  advanceRtcRegisters(r, 60);
  CHECK(r[0] == 0 && r[1] == 1 && r[4] == 0x80);

  // Halt bit freezes registers.
  uint8_t halted[5] = {1, 2, 3, 4, 0x40};
  advanceRtcRegisters(halted, 500);
  CHECK(halted[0] == 1 && halted[1] == 2 && halted[2] == 3 && halted[3] == 4 && halted[4] == 0x40);

  // Invalid sec=63 rolls to 0 without advancing minute.
  uint8_t inv[5] = {63, 5, 0, 0, 0};
  advanceRtcRegisters(inv, 1);
  CHECK(inv[0] == 0 && inv[1] == 5);

  // Wall-clock anchor, forward catch-up, backward re-anchor, halt-then-resume without jump.
  RtcState st;
  uint8_t live[5] = {0, 0, 0, 0, 0};
  CHECK(!catchUpRtc(st, live, true, 5000));
  CHECK(st.hasWallAnchor && st.lastWallEpoch == 5000);
  CHECK(catchUpRtc(st, live, true, 5000 + 3725));
  CHECK(live[0] == 5 && live[1] == 2 && live[2] == 1 && live[3] == 0);
  CHECK(!catchUpRtc(st, live, true, 5000 + 3725 - 50));  // backward clock re-anchors
  CHECK(catchUpRtc(st, live, true, 5000 + 3725 - 50 + 10));
  CHECK(live[0] == 15 && live[1] == 2 && live[2] == 1);
  live[4] = 0x40;
  CHECK(!catchUpRtc(st, live, true, 99999));
  live[4] = 0x00;
  CHECK(!catchUpRtc(st, live, true, 99999));
  CHECK(live[0] == 15 && live[1] == 2 && live[2] == 1);

  // No-clock emulated-time accumulator (~59.7 fps).
  RtcState emuSt;
  uint8_t emuRegs[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 59; ++i) CHECK(!catchUpRtc(emuSt, emuRegs, false, 0, 16743));
  CHECK(emuRegs[0] == 0);
  CHECK(catchUpRtc(emuSt, emuRegs, false, 0, 16743));
  CHECK(emuRegs[0] == 1);
  bool ticked = false;
  for (int i = 0; i < 60; ++i) ticked = catchUpRtc(emuSt, emuRegs, false, 0, 16743) || ticked;
  CHECK(ticked && emuRegs[0] == 2);

  // Footer encode/decode (48B and legacy 44B) + masking.
  uint8_t realIn[5] = {0xFF, 0x7F, 0x3F, 0xAB, 0xFF};
  uint8_t latchIn[5] = {10, 20, 12, 30, 0x81};
  uint8_t footer[kRtcFooterBytes] = {};
  encodeRtcFooter(realIn, latchIn, 1700000123LL, footer);
  uint8_t realOut[5] = {}, latchOut[5] = {};
  int64_t epochOut = 0;
  CHECK(decodeRtcFooter(footer, kRtcFooterBytes, realOut, latchOut, epochOut));
  CHECK(realOut[0] == 0x3F && realOut[1] == 0x3F && realOut[2] == 0x1F && realOut[3] == 0xAB && realOut[4] == 0xC1);
  CHECK(latchOut[0] == 10 && latchOut[1] == 20 && latchOut[2] == 12 && latchOut[3] == 30 && latchOut[4] == 0x81);
  CHECK(epochOut == 1700000123LL);
  CHECK(decodeRtcFooter(footer, kRtcLegacyFooterBytes, realOut, latchOut, epochOut));
  CHECK(epochOut == 1700000123LL);
  CHECK(!decodeRtcFooter(footer, 47, realOut, latchOut, epochOut));

  CHECK(isAcceptedSaveSize(32768, true, 32768));
  CHECK(isAcceptedSaveSize(32768, true, 32768 + 44));
  CHECK(isAcceptedSaveSize(32768, true, 32768 + 48));
  CHECK(!isAcceptedSaveSize(32768, true, 32767));
  CHECK(!isAcceptedSaveSize(32768, true, 32768 + 47));
  CHECK(isAcceptedSaveSize(0, true, 48));
  CHECK(isAcceptedSaveSize(0, true, 44));
  CHECK(!isAcceptedSaveSize(0, true, 0));
  CHECK(!isAcceptedSaveSize(0, false, 0));

  // Live MBC3 program: enable RAM/RTC, write 0xFF to bank 0x08 (mask 0x3F), latch,
  // read banks 0x08, 0x0D, 0x0E, 0x0F (OOB -> 0xFF), ignore OOB write, store results in SRAM[0..3].
  const std::vector<uint8_t> prog = {
      0xF3, 0x3E, 0x0A, 0xEA, 0x00, 0x00, 0x3E, 0x08, 0xEA, 0x00, 0x40, 0x3E, 0xFF, 0xEA, 0x00, 0xA0,
      0x3E, 0x00, 0xEA, 0x00, 0x60, 0x3E, 0x01, 0xEA, 0x00, 0x60, 0xFA, 0x00, 0xA0, 0x47,
      0x3E, 0x0D, 0xEA, 0x00, 0x40, 0x3E, 0x55, 0xEA, 0x00, 0xA0, 0xFA, 0x00, 0xA0, 0x4F,
      0x3E, 0x0E, 0xEA, 0x00, 0x40, 0xFA, 0x00, 0xA0, 0x57,
      0x3E, 0x0F, 0xEA, 0x00, 0x40, 0xFA, 0x00, 0xA0, 0x5F,
      0x3E, 0x00, 0xEA, 0x00, 0x40,
      0x78, 0xEA, 0x00, 0xA0, 0x79, 0xEA, 0x01, 0xA0, 0x7A, 0xEA, 0x02, 0xA0, 0x7B, 0xEA, 0x03, 0xA0,
      0x18, 0xFE,
  };

  // Peanut-GB 0x10 MBC3 + RAM + RTC.
  const std::vector<uint8_t> dmgRtcRom = makeCartRom("DMGRTC", false, 0x10, 0x03, prog);
  PeanutBridge pb;
  pb.rom = dmgRtcRom.data();
  pb.romSize = dmgRtcRom.size();
  pb.cartRam.resize(32768, 0xAA);
  pb.fb.resize(kFrameBytes, 0);
  gb_s gb = {};
  CHECK(gb_init(&gb, pRomRead, pRamRead, pRamWrite, pError, &pb) == GB_INIT_NO_ERROR);
  gb_init_lcd(&gb, pDrawLine);
  for (int i = 0; i < 3; ++i) gb_run_frame(&gb);
  CHECK(!pb.fatalCalled);
  CHECK(pb.cartRam[0] == 0x3F && pb.cartRam[1] == 0xFF && pb.cartRam[2] == 0xFF && pb.cartRam[3] == 0xFF);
  CHECK(gb.rtc_real.bytes[0] == 0x3F && gb.rtc_latched.bytes[0] == 0x3F);

  // Peanut-GB 0x0F RAM-less MBC3: reading 0xA000 must return 0xFF safely with empty cartRam.
  const std::vector<uint8_t> ramlessProg = {
      0xF3, 0x3E, 0x0A, 0xEA, 0x00, 0x00, 0xFA, 0x00, 0xA0, 0xEA, 0x00, 0xC0, 0x18, 0xFE,
  };
  const std::vector<uint8_t> dmg0fRom = makeCartRom("DMG0F", false, 0x0F, 0x00, ramlessProg);
  PeanutBridge pb0f;
  pb0f.rom = dmg0fRom.data();
  pb0f.romSize = dmg0fRom.size();
  pb0f.fb.resize(kFrameBytes, 0);
  gb_s gb0f = {};
  CHECK(gb_init(&gb0f, pRomRead, pRamRead, pRamWrite, pError, &pb0f) == GB_INIT_NO_ERROR);
  gb_init_lcd(&gb0f, pDrawLine);
  for (int i = 0; i < 2; ++i) gb_run_frame(&gb0f);
  CHECK(!pb0f.fatalCalled && gb0f.wram[0] == 0xFF);

  // Walnut-CGB 0x10 MBC3 + RAM + RTC.
  const std::vector<uint8_t> cgbRtcRom = makeCartRom("CGBRTC", true, 0x10, 0x03, prog);
  WalnutBridge wb;
  wb.fb.resize(kFrameBytes, 0);
  int wInit = -99;
  WalnutCgbContext* ctx = walnut_cgb_create(cgbRtcRom.data(), cgbRtcRom.size(), wDrawLine, wFatal, &wb, &wInit);
  CHECK(ctx != nullptr && wInit == WALNUT_CGB_INIT_NO_ERROR);
  if (ctx) {
    for (int i = 0; i < 3; ++i) walnut_cgb_run_frame_ex(ctx, 1);
    const uint8_t* ram = walnut_cgb_save_ram(ctx);
    CHECK(ram != nullptr && ram[0] == 0x3F && ram[1] == 0xFF && ram[2] == 0xFF && ram[3] == 0xFF);
    uint8_t wReal[5] = {}, wLatch[5] = {};
    walnut_cgb_get_rtc(ctx, wReal, wLatch);
    CHECK(wReal[0] == 0x3F && wLatch[0] == 0x3F);
    const uint8_t setR[5] = {0xFF, 0x05, 0x06, 0x07, 0xFF};
    walnut_cgb_set_rtc_raw(ctx, setR, nullptr);
    walnut_cgb_clear_rtc_counter(ctx);
    walnut_cgb_get_rtc(ctx, wReal, nullptr);
    CHECK(wReal[0] == 0x3F && wReal[1] == 0x05 && wReal[2] == 0x06 && wReal[3] == 0x07 && wReal[4] == 0xC1);
    walnut_cgb_destroy(ctx);
  }

  // Walnut-CGB 0x0F RAM-less MBC3.
  const std::vector<uint8_t> cgb0fRom = makeCartRom("CGB0F", true, 0x0F, 0x00, ramlessProg);
  WalnutBridge wb0f;
  wb0f.fb.resize(kFrameBytes, 0);
  int w0fInit = -99;
  WalnutCgbContext* ctx0f = walnut_cgb_create(cgb0fRom.data(), cgb0fRom.size(), wDrawLine, wFatal, &wb0f, &w0fInit);
  CHECK(ctx0f != nullptr && w0fInit == WALNUT_CGB_INIT_NO_ERROR);
  if (ctx0f) {
    CHECK(walnut_cgb_save_size(ctx0f) == 0);
    for (int i = 0; i < 2; ++i) walnut_cgb_run_frame_ex(ctx0f, 1);
    CHECK(walnut_cgb_has_fatal_error(ctx0f) == 0);
    walnut_cgb_destroy(ctx0f);
  }
}

void testDmgFrameSkip() {
  const std::vector<uint8_t> dmgRom = makeTestRom("SKIPTEST", false);
  PeanutBridge pb;
  pb.rom = dmgRom.data();
  pb.romSize = dmgRom.size();
  pb.cartRam.resize(8192, 0);
  pb.fb.resize(einkboy::kFrameBytes, 0);
  gb_s gb = {};
  CHECK(gb_init(&gb, pRomRead, pRamRead, pRamWrite, pError, &pb) == GB_INIT_NO_ERROR);
  gb_init_lcd(&gb, pDrawLine);
  gb_run_frame(&gb);
  pb.linesDrawn = 0;
  gb.direct.frame_skip = 1;
  gb.display.frame_skip_count = 0;
  gb_run_frame(&gb);
  CHECK(pb.linesDrawn == 0);
  pb.linesDrawn = 0;
  gb.direct.frame_skip = 1;
  gb.display.frame_skip_count = 1;
  gb_run_frame(&gb);
  CHECK(pb.linesDrawn == einkboy::kScreenHeight);
}

void testSaveStateSlots() {
  using namespace einkboy;

  const uint8_t vec[] = "123456789";
  CHECK(crc32(vec, 9) == 0xCBF43926U);

  const std::vector<uint8_t> romA = makeTestRom("SLOTA", false);
  std::vector<uint8_t> romB = makeTestRom("SLOTB", false);
  CHECK(computeRomFingerprint(romA.data(), romA.size()) != computeRomFingerprint(romB.data(), romB.size()));

  char sp[128] = {}, tp[128] = {};
  CHECK(buildSlotPaths("/roms/zelda.gb", 1, sp, sizeof(sp), tp, sizeof(tp)));
  CHECK(std::strcmp(sp, "/roms/zelda.st1") == 0 && std::strcmp(tp, "/roms/zelda.st1.tmp") == 0);
  CHECK(buildSlotPaths("/roms/zelda.gb", 3, sp, sizeof(sp), tp, sizeof(tp)));
  CHECK(std::strcmp(sp, "/roms/zelda.st3") == 0);
  CHECK(!buildSlotPaths("/roms/zelda.gb", 0, sp, sizeof(sp), tp, sizeof(tp)));
  CHECK(!buildSlotPaths("/roms/zelda.gb", 4, sp, sizeof(sp), tp, sizeof(tp)));

  RtcState rtcIn;
  rtcIn.lastWallEpoch = 1767225600LL;
  rtcIn.subsecUs = 123456U;
  rtcIn.hasWallAnchor = true;
  uint8_t rtcBuf[kSaveStateRtcBytes] = {};
  encodeSaveStateRtc(rtcIn, rtcBuf);
  RtcState rtcOut;
  decodeSaveStateRtc(rtcBuf, rtcOut);
  CHECK(rtcOut.lastWallEpoch == rtcIn.lastWallEpoch && rtcOut.subsecUs == rtcIn.subsecUs && rtcOut.hasWallAnchor);

  SaveStateHeader h;
  h.coreKind = 1;
  h.romFingerprint = computeRomFingerprint(romA.data(), romA.size());
  h.romSize = static_cast<uint32_t>(romA.size());
  h.coreStateBytes = 16;
  h.cartRamBytes = 8;
  h.rtcStateBytes = kSaveStateRtcBytes;
  std::vector<uint8_t> blob(kSaveStateHeaderBytes + 16 + 8 + kSaveStateRtcBytes, 0x3C);
  h.payloadCrc32 = crc32(blob.data() + kSaveStateHeaderBytes, 16 + 8 + kSaveStateRtcBytes);
  CHECK(serializeSaveStateHeader(h, blob.data(), blob.size()) == kSaveStateHeaderBytes);
  SaveStateHeader decoded;
  CHECK(validateSaveState(blob.data(), blob.size(), 1, h.romFingerprint, romA.size(), 16, 8, true, decoded));
  CHECK(!validateSaveState(blob.data(), blob.size() - 1, 1, h.romFingerprint, romA.size(), 16, 8, true, decoded));
  CHECK(!validateSaveState(blob.data(), blob.size(), 2, h.romFingerprint, romA.size(), 16, 8, true, decoded));
  CHECK(!validateSaveState(blob.data(), blob.size(), 1, h.romFingerprint ^ 1U, romA.size(), 16, 8, true, decoded));
  CHECK(!validateSaveState(blob.data(), blob.size(), 1, h.romFingerprint, romA.size(), 16, 8, false, decoded));
  blob[kSaveStateHeaderBytes] ^= 0xFFU;
  CHECK(!validateSaveState(blob.data(), blob.size(), 1, h.romFingerprint, romA.size(), 16, 8, true, decoded));
  blob[0] = 'X';
  CHECK(!deserializeSaveStateHeader(blob.data(), blob.size(), decoded));

  // Live Peanut-GB save/mutate/restore round-trip.
  PeanutBridge pb;
  pb.rom = romA.data();
  pb.romSize = romA.size();
  pb.cartRam.resize(8192, 0);
  pb.fb.resize(kFrameBytes, 0);
  gb_s gb = {};
  CHECK(gb_init(&gb, pRomRead, pRamRead, pRamWrite, pError, &pb) == GB_INIT_NO_ERROR);
  gb_init_lcd(&gb, pDrawLine);
  gb_run_frame(&gb);
  gb.wram[0] = 0x42;
  pb.cartRam[0] = 0x99;
  std::vector<uint8_t> dmgSnap(sizeof(gb_s));
  std::memcpy(dmgSnap.data(), &gb, sizeof(gb_s));
  gb.wram[0] = 0x00;
  pb.cartRam[0] = 0x00;
  auto* savedRom = gb.gb_rom_read;
  auto* savedPriv = gb.direct.priv;
  auto* savedLcd = gb.display.lcd_draw_line;
  std::memcpy(&gb, dmgSnap.data(), sizeof(gb_s));
  gb.gb_rom_read = savedRom;
  gb.direct.priv = savedPriv;
  gb.display.lcd_draw_line = savedLcd;
  CHECK(gb.wram[0] == 0x42);
  pb.linesDrawn = 0;
  gb_run_frame(&gb);
  CHECK(!pb.fatalCalled && pb.linesDrawn == kScreenHeight);

  // Live Walnut-CGB save/mutate/restore round-trip.
  const std::vector<uint8_t> cgbRom = makeTestRom("CGBSNAP", true);
  WalnutBridge wb;
  wb.fb.resize(kFrameBytes, 0);
  int wInit = -99;
  WalnutCgbContext* ctx = walnut_cgb_create(cgbRom.data(), cgbRom.size(), wDrawLine, wFatal, &wb, &wInit);
  CHECK(ctx != nullptr && wInit == WALNUT_CGB_INIT_NO_ERROR);
  if (ctx) {
    walnut_cgb_run_frame_ex(ctx, 1);
    const size_t sz = walnut_cgb_state_size(ctx);
    CHECK(sz > 0);
    std::vector<uint8_t> snap(sz);
    CHECK(walnut_cgb_save_state(ctx, snap.data(), snap.size()) == 1);
    CHECK(walnut_cgb_load_state(ctx, snap.data(), sz - 1) == 0);
    CHECK(walnut_cgb_load_state(ctx, snap.data(), snap.size()) == 1);
    wb.linesDrawn = 0;
    walnut_cgb_run_frame_ex(ctx, 1);
    CHECK(!wb.fatalCalled && wb.linesDrawn == kScreenHeight);
    walnut_cgb_destroy(ctx);
  }
}

void testSceneCleanAndVideoOverrides() {
  using namespace einkboy;

  // Settings::autoClean == 2 (SCENE) round-trip and invalid clamp.
  Settings s;
  s.autoClean = 2;
  uint8_t buf[kSettingsBinarySize] = {};
  CHECK(serializeSettings(s, buf, sizeof(buf)) == kSettingsBinarySize);
  Settings dec;
  CHECK(deserializeSettings(buf, sizeof(buf), dec) && dec.autoClean == 2);
  buf[13] = 3;
  CHECK(deserializeSettings(buf, sizeof(buf), dec) && dec.autoClean == 0);

  // Scene-change detection on DMG and CGB.
  std::vector<uint8_t> a(100, 0), b(100, 0);
  CHECK(!detectSceneChange(a.data(), b.data(), a.size(), false));
  std::fill_n(b.begin(), 10, 3);
  CHECK(!detectSceneChange(a.data(), b.data(), a.size(), false));
  std::fill_n(b.begin(), 50, 3);
  CHECK(detectSceneChange(a.data(), b.data(), a.size(), false));

  std::fill(a.begin(), a.end(), 100);
  std::fill(b.begin(), b.end(), 147);  // diff 47 < 48
  CHECK(!detectSceneChange(a.data(), b.data(), a.size(), true));
  std::fill(b.begin(), b.end(), 100);
  std::fill_n(b.begin(), 40, 200);
  CHECK(!detectSceneChange(a.data(), b.data(), a.size(), true));
  std::fill_n(b.begin(), 50, 200);
  CHECK(detectSceneChange(a.data(), b.data(), a.size(), true));

  // Per-game video overrides path, diff, serialize/parse, apply, and empty diff.
  char vp[128] = {}, vtmp[128] = {};
  CHECK(buildVideoOverridePath("/roms/tetris.gb", vp, sizeof(vp), vtmp, sizeof(vtmp)));
  CHECK(std::strcmp(vp, "/roms/tetris.gb.video") == 0);
  CHECK(std::strcmp(vtmp, "/roms/tetris.gb.video.tmp") == 0);

  Settings global;
  global.refresh = 0;
  global.ditherMode = 0;
  global.scaleMode = 0;
  global.autoClean = 0;
  global.spiClock = 0;
  Settings eff = global;
  eff.refresh = 3;
  eff.autoClean = 2;
  eff.layout = 1;  // non-video field ignored by diff
  const GameVideoOverrides diff = diffVideoOverrides(global, eff);
  CHECK(!diff.isEmpty() && diff.refresh == 3 && diff.autoClean == 2 && diff.ditherMode == -1);

  char txt[128] = {};
  const size_t n = serializeVideoOverrides(diff, txt, sizeof(txt));
  CHECK(n > 0);
  GameVideoOverrides parsed;
  CHECK(parseVideoOverrides(std::string_view(txt, n), parsed));
  CHECK(parsed.refresh == 3 && parsed.autoClean == 2 && parsed.ditherMode == -1 && parsed.scaleMode == -1 &&
        parsed.spiClock == -1);

  // Unknown keys / comments / out-of-range ignored.
  GameVideoOverrides noisy;
  CHECK(parseVideoOverrides("# comment\nbadkey=1\ndither=9\nscale=1\n", noisy));
  CHECK(noisy.ditherMode == -1 && noisy.scaleMode == 1);

  Settings otherGlobal;
  otherGlobal.ditherMode = 2;
  const Settings merged = applyVideoOverrides(otherGlobal, parsed);
  CHECK(merged.refresh == 3 && merged.autoClean == 2 && merged.ditherMode == 2);

  const GameVideoOverrides empty = diffVideoOverrides(global, global);
  CHECK(empty.isEmpty() && serializeVideoOverrides(empty, txt, sizeof(txt)) == 0);
}

}  // namespace

int main() {
  testCoreHelpers();
  testSettingsAndButtons();
  testLayoutAndDither();
  testEmulatorSmoke();
  testMbc3RtcAndBounds();
  testDmgFrameSkip();
  testSaveStateSlots();
  testSceneCleanAndVideoOverrides();
  std::printf("%d checks, %d failed\n", gChecks, gFailed);
  return gFailed == 0 ? 0 : 1;
}
