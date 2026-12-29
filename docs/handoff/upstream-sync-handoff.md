# XSlate Upstream Sync & Extended-Dessen Handoff Guide

**Snapshot date:** 2026-12-29  
**Purpose:** Complete context for another agent (with PlatformIO ESP32-S3 toolchain access and/or target hardware) to pull the isolated GitHub branches, finish firmware compile & hardware verification, decide/execute Dessen Stage D2 & D3, and revisit the Phase 6 upstream watchlist.

---

## 1. Quick-Start Clone & Branch Map

Everything from Phases 0–5 is published on **isolated branches**. Production/default branches (`xslate`, `main`, `master`) were **not** modified.

| Repository | GitHub URL | Isolated Branch | Tip SHA | Base Branch (Untouched) | Notes |
|---|---|---|---|---|---|
| `glintux/XSlate` | https://github.com/glintux/XSlate | `feat/upstream-sync-handoff` | _(this branch; `feat/upstream-sync-phase5-einkboy` @ `2e9e4a3` + this doc)_ | `xslate` (`857108a`) | Contains all 23 Phase 0–5 commits stacked cleanly |
| `glintux/freeink-sdk` | https://github.com/glintux/freeink-sdk | `xslate/sdk` | `a184e516` | `main` (`0a43af30`) | Exact submodule gitlink recorded by `XSlate`; merged `Free-Ink/freeink-sdk` `main` (`eb38ed49`) |
| `glintux/dessen` | https://github.com/glintux/dessen | `xslate/ext-v1` | `44b1a07` | `master` (`0a77ec1`) | Fork of `Free-Ink/dessen`; `abi/freeink.api` untouched |
| `glintux/XSlate-Apps` | https://github.com/glintux/XSlate-Apps | `feat/dessen-stage-d1` | `6fcec82` | `main` (`2ca6433`) | Adds `sdk/build_dessen.sh`, `sdk/xslate_on_dessen.c`, `sdk/dessen_cxx/`; zero edits to `games/*` or `apps/*` |

### Clone Commands

```bash
# 1. Main firmware repo (submodule freeink-sdk checks out a184e516 from glintux/freeink-sdk xslate/sdk)
git clone --recurse-submodules -b feat/upstream-sync-handoff https://github.com/glintux/XSlate.git

# 2. Companion Extended-Dessen fork (needed for VM changes, gen_api.py, and build_dessen.sh SDK headers)
git clone -b xslate/ext-v1 https://github.com/glintux/dessen.git
git -C dessen remote add upstream https://github.com/Free-Ink/dessen.git

# 3. Companion XSlate-Apps repo (needed to build .dvm / .xapp Stage D1 bundles and execute Stage D2)
git clone -b feat/dessen-stage-d1 https://github.com/glintux/XSlate-Apps.git
```

> **Note on `XSlate/.gitmodules`:** Already aligned to `url = https://github.com/glintux/freeink-sdk.git` and `branch = xslate/sdk` (commit `43b9635`).  
> **Note on `XSlate-Apps/sdk/build_dessen.sh` line 13:** Default `DESSEN_SDK` points to `/home/antigravity/glintux/dessen/sdk`. Pass `DESSEN_SDK=/path/to/dessen/sdk` explicitly when building on another machine (or update line 13 during Stage D2).

### Stacked Phase Branch Lineage (inside `glintux/XSlate`, local during original run)

Only `feat/upstream-sync-handoff` was pushed to `glintux/XSlate` to keep the remote isolated and clean; it contains the complete linear commit stack from `xslate` (`857108a`):

- Phase 0–1 (7 commits, `43b9635`..`4b467cb`)
- Phase 2 (5 commits, `af1f8cb`..`bcd5cb6`)
- Phase 3 Stage D1 (2 commits, `454579f`..`6133865`)
- Phase 4 (4 commits, `2b19615`..`fbdb623`)
- Phase 5 EinkBoy (5 commits, `a7c36ea`..`2e9e4a3`)
- Handoff doc commit (HEAD of `feat/upstream-sync-handoff`)

---

## 2. Locked Architectural Decisions & Hard Invariants

1. **Dessen Strategy = Option B (Unified Extended-Dessen)**
   - Keep `dessen/abi/freeink.api` (`0–105`, reserving `0–159`) **100% untouched** relative to `Free-Ink/dessen` `master` (`0a77ec1`).
   - All XSlate-specific syscalls live in `dessen/abi/xslate_ext.api` (`160–184`, 23 syscalls):
     - `160–164`: Display & Toybox chrome (`xs_refresh`, `xs_header_band`, `xs_draw_text`, `xs_measure_text`, `xs_ui_metric`).
     - `165–173`: Timing, touch stream, sleep, logging, plugins, sleep agenda, fs size, text input (`xs_wait_event_timeout`, `xs_millis`, `xs_touch_pop`, `xs_prevent_sleep`, `xs_log`, `xs_has_plugin`, `xs_set_sleep_agenda`, `xs_fs_size`, `xs_text_input`).
     - `176–184`: LinkPlay / ESP-NOW nearby multiplayer (`xs_link_start`, `xs_link_update`, `xs_link_is_first`, `xs_link_peer_name`, `xs_link_send`, `xs_link_recv`, `xs_link_say`, `xs_link_take_say`, `xs_link_stop`).
     - Slots `174–175` and `185–191` remain available for future XSlate extensions without touching upstream numbering.
   - IMU (`sys_imu_enable` / `sys_imu_accel`) maps onto upstream syscall `84 accel` (`freeink.api:137`) — no extension syscall needed.
   - VM builds with `-DDVM_RVC=1` (in both `platformio.ini` and `platformio.sim.ini`) for RV32IMC compressed instructions.
   - **Gating rule:** Stage D1 on-device hardware benchmarks **must pass** before cutting over `AppStoreActivity` (Stage D2) or removing `lib/wasm3` / `WasmAppActivity` (Stage D3). Currently `lib/wasm3/`, `WasmAppActivity.*`, and `AppStoreActivity.*` are **untouched**.

2. **Phase 6 Watchlist Rule**
   - Do **not** port unmerged upstream PRs. Re-check upstream PR status first and only port PRs that have merged upstream (and don't collide with XSlate seams).

3. **XSlate Firmware Rules & Seams to Preserve**
   - Follow `XSlate/AGENTS.md`: no bare `new` (use `makeUniqueNoThrow<T>()` / `new (std::nothrow)` + null check + `LOG_ERR`), all SD access through `HalStorage`/`HalFile` (never raw `SdFat`/`FsFile`/`SdSpiCard`/`SDCardManager`), omit redundant `file.close()` on local `HalFile`s except before `Storage.remove`/`Storage.rename`.
   - Preserve XSlate-specific features/seams: Marginalia AI Companion, Audiobookshelf plugin, 5-slot status bar, Night Mode image visibility, Picco image skip, BookSearch/ImageZoom, standalone `Section` guards, `setCaptureFootnotes(false)`, guidelines/guide dots, Games/Apps shelf hooks, Picco `0xE0000` partition guards (`./scripts_local/check-partitions.sh`), `DisplayOpGuard` + `PanelSpan` + `paintclock::notePainted()`.
   - Do **not** modify `xslate`, `main`, or `master` directly; work on feature branches / PRs.
   - Use `./bin/clang-format-fix -g` (requires `clang-format >= 21`; never invoke raw `clang-format`).

---

## 3. Completed & Verified Work (Phases 0–5)

### Commit Inventory (`XSlate`: `857108a..2e9e4a3`)

**Phase 0 + Phase 1 (Core correctness & SDK sync)**
- `43b9635` — `chore(sdk): align .gitmodules branch and sync Free-Ink/freeink-sdk main (eb38ed49)`
- `ec9e9d3` — `fix(reader): handle CDATA blocks and spaced wildcards in BookTextScanner (CrossInk 8b10cbfd)`
- `a2bc1b5` — `test(epub): add missing drawPixel stub in ChapterHtmlSlimParserTest`
- `f43b4ab` — `fix(epub): resolve footnote anchors accurately and fix round-trip navigation (#4887, #4924)` (`SECTION_FILE_VERSION` = `84`, `SECTION_FILE_PARTIAL_VERSION` adjusts in lockstep)
- `2525798` — `feat(library): hide My Clippings.txt and crash_report.txt from Library, Cover Grid, and Next Book (#4471)`
- `19fc994` — `fix(cache): publish complete cover caches atomically (CrossInk 7a949638)`
- `4b467cb` — `fix(library): prevent Library author identity collisions (CrossInk #1055)` (`CLIX_FOLD_VERSION` = `6`)
- _Skipped (already present in XSlate):_ CrossPoint `#4636`, `#4752`, `#4891`.

**Phase 2 (Performance & flash stripping)**
- `af1f8cb` — `test(reader): fix clipping_highlight_planes marker for Picco guard`
- `52b08fe` — `perf(reader): prerender next page during page-turn refresh (#4518)`
- `f380038` — `perf(png): route PNGdec zlib CRC-32 to ESP ROM and guard S3 SIMD include (#4960)`
- `c02c82e` — `perf(i18n): remove unused CHARACTER_SETS flash table (#4875)`
- `bcd5cb6` — `perf(flash): strip unused code and i18n strings per board (#4852)`

**Phase 3 (Extended-Dessen Stage D1)**
- `454579f` — `feat(dessen): vendor Extended-Dessen RV32IMC VM and FreeInk host binding` (`lib/dessen/{library.json,vm/,sdk/,freeink/}`, `-DDVM_RVC=1` in `platformio.ini` and `platformio.sim.ini`)
- `6133865` — `feat(apps): add DessenAppActivity runtime, manifest detection, and host tests` (`XAppManifest.{h,cpp}`, `DessenAppActivity.{h,cpp}`, `Shelf.cpp`, `test/dessen_runtime/` with `fixtures/xsext_test.bin`)
- Companion `glintux/dessen` `xslate/ext-v1` @ `44b1a07` (`abi/xslate_ext.api`, `tools/gen_api.py`, generated dispatch/headers, `DessenServices.h`, `DessenFreeInk.{h,cpp}`, `DesktopServices.{h,cpp}`, `Session.cpp`, `apps/xsext_test.c`, `freeink/test_host.cpp`, `Makefile`).
- Companion `glintux/XSlate-Apps` `feat/dessen-stage-d1` @ `6fcec82` (`sdk/xslate_api.h`, `sdk/build_dessen.sh`, `sdk/xslate_app.ld`, `sdk/xslate_crt0.S`, `sdk/xslate_cxx_rt.cpp`, `sdk/xslate_on_dessen.c`, 17 freestanding headers in `sdk/dessen_cxx/`).

**Phase 4 (Fonts, reader settings, progress safety, battery smoothing)**
- `2b19615` — `feat(fonts): add Enclosed CJK Letters and Months to the cjk preset (#4906)`
- `0da2f18` — `feat(reader): add Book's Style option to Paragraph Indentation (#4940)` (`PARAGRAPH_INDENT_BOOK_STYLE = UINT8_MAX`, `BookSettings::INDENT_BOOK_STYLE = 0xFE` to avoid collision with `BookSettings::USE_GLOBAL = 0xFF`)
- `2b80954` — `fix(reader): preserve unreadable EPUB and XTC progress files (CrossInk 9ff5b10f)` (standalone `src/activities/reader/ProgressFallbackGuard.h`)
- `fbdb623` — `fix(power): reset ADC battery smoothing on USB/charge state transitions (CrossInk ea1b3557)` (`HalPowerManager.{h,cpp}`)

**Phase 5 (EinkBoy upstream sync from `kuslota/InkBoy` + `kuslota/esp32-gameboy`)**
- `a7c36ea` — `feat(einkboy): add MBC3 RTC persistence and fix out-of-bounds RTC bank accesses` (48B/44B BGB/VBA-M footer, RAM-less `0x0F`, `readWallEpoch()` via `std::time(nullptr)` with non-simulator `halClock.localTime()` fallback, PeanutGB + all 7 WalnutCGB `cart_ram_bank >= 0x08` sites guarded to `<= 0x0C` plus `!num_ram_banks` guards, `walnut_cgb_get_rtc`/`walnut_cgb_set_rtc_raw`/`walnut_cgb_clear_rtc_counter`)
- `0725fff` — `perf(einkboy): skip undisplayed DMG scanline rendering in Peanut-GB` (`gb->direct.frame_skip = 1`, `gb->display.frame_skip_count = draw ? 1 : 0`, unified `shouldDrawFrame()` / `noteFrameConsumed()`)
- `e69934e` — `feat(einkboy): add 3 save-state slots and safe resume save guard` (`.st1`–`.st3`, 40B `EKST` header + CRC-32 + ROM fingerprint, atomic `.tmp`+rename, `walnut_cgb_save_state`/`walnut_cgb_load_state` restoring all 11 host pointers + `fixPalette`/`luminance`, PeanutGB 9-pointer restore, `ranAnyFrame || loadedFromSlot` `.sav` guard, dynamic `buildInGameMenu()` row height)
- `c38a6db` — `feat(einkboy): add scene-change clean refresh and per-game video overrides` (`Settings::autoClean == 2` / `"SCENE"`, 1.5s cooldown, `detectSceneChange()`, `SettingRow::Scope`, `<romPath>.video` key=value overrides, `AUTO 60S` timer restricted to `autoClean == 1`, dynamic `buildSettings()` row height clamped `[34, 52]`)
- `2e9e4a3` — `test(einkboy): add host tests for MBC3 RTC, DMG frame skip, save states, scene clean, and video overrides` (`makeCartRom` jumps from `0x100` to `0x200` to keep the cartridge header intact)

### Verification Completed in Original VM

| Check | Result | Notes |
|---|---|---|
| `dessen` `make test RUST=no RISCV=riscv64-unknown-elf- FREEINK_SDK=<XSlate>/freeink-sdk` | **PASS (`rv32im` and `rv32imc`)** | Phase 3 (`xslate/ext-v1` @ `44b1a07`) |
| `XSlate` full CTest (`ctest --test-dir test/build --output-on-failure`) | **1270/1270 PASS (75.77s)** | Phase 5 (`2e9e4a3`); Phase 4 also passed 1270/1270 |
| `host-tests/einkboy/run.sh` | **246 checks, 0 failed** | Up from 87; covers live `0x10`/`0x0F`, OOB banks, frame skip, save states, scene clean, `.video` |
| `host-tests/{appslot,appwifi,homeshelf,cacheguard,panelclock,statusbar}/run.sh` | **All PASS** | `11`, `9`, `175`, `23`, `11`, `44` checks |
| `./scripts_local/check-partitions.sh` | **PASS** | X4 Pro `0x10000`/`0x800000`, Picco `0x20000`/`0xE0000` |
| `host-tests/ui/run.sh` (post-5.4 `EinkBoyScreens`) | **EinkBoy checks PASS** | 37 unrelated pre-existing failures remain (see §5) |
| Static hygiene on Phase 5 diff | **CLEAN** | Zero bare `new`, zero raw `SdFat`/`FsFile`, zero edits to `lib/wasm3`/`WasmAppActivity`/`AppStoreActivity` |

### Stage D1 Host Benchmark (Portrait `480×800`, `DESSEN_BOARD=both`, `DESSEN_NOW=1767225600`)

| App | WASM `.xapp` | Dessen `.xapp` | Size Delta | Raw `.dvm` | ELF `.text / .data / .bss` | `mem_kb` | Host Instructions / Time | Smoke Output |
|---|---:|---:|---:|---:|---|---:|---|---|
| `go` | 18,535 B | 16,054 B | **-13.4%** | 21,793 B | `21,584 / 209 / 527` | 512 | `35,863,671` / `0.718s` | `go_v2.sav` (208 B), exit 0 |
| `sketchpad` | 21,968 B | 15,270 B | **-30.5%** | 21,164 B | `20,812 / 352 / 65,656` | 512 | `5,450,715` / `0.123s` | `index.bin` (24 B) + `sketch_00.bmp` (38,942 B), exit 0 |
| `daybook` | 111,712 B | 67,274 B | **-39.8%** | 111,700 B | `110,680 / 1,020 / 940` | 1024 | `318,062` / `0.009s` | `sleep-agenda.txt` (38 B), exit 0 |

Landscape `800×480` host smoke runs also exited 0 with zero faults (`go`: `24,952` inst / `0.005s`; `sketchpad`: `5,175,331` inst / `0.122s`; `daybook`: `263,699` inst / `0.005s`).

---

## 4. What Remains (Ordered Execution Checklist)

### Task A — PlatformIO Firmware Compile, Link & Formatting (DO FIRST)

PlatformIO could **not** run in the original remote VM because downloading `esp32-core-3.3.11.tar.xz` hit an `SSLCertVerificationError`. **Do this first** on a machine with working PlatformIO/SSL:

1. Build all target environments in `XSlate`:
   - `pio run -e x4pro`
   - `pio run -e sticky`
   - `pio run -e picco`
   - `pio run -e default`
   - `pio run -e papermono`
   - `pio run -e eego_a4`
   - Check simulator builds from `platformio.sim.ini`: `simulator`, `simulator_x3`, `simulator_picco`, `simulator_x4_pro` (note `-DDVM_RVC=1` is set in both `platformio.ini` and `platformio.sim.ini`).
2. **ESP32-only files never compiled by host tests — inspect compiler output closely:**
   - `src/apps_local/runtime/DessenAppActivity.{h,cpp}` + `lib/dessen/{vm,sdk,freeink}/*`
   - `src/apps_local/einkboy/EinkBoyActivity.{h,cpp}` (includes `<HalClock.h>`, `walnut_cgb_get_rtc`/`set_rtc_raw`/`clear_rtc_counter`, `walnut_cgb_state_size`/`save_state`/`load_state`, `std::mktime`, `std::time`, `PsramBuffer`, `sceneChanged`)
   - `lib/hal/HalPowerManager.{h,cpp}` (`BatteryMonitor::readStatus()`, `isExternalPowerPresent(bool*)`)
   - `src/activities/reader/EpubReaderActivity.{h,cpp}` & `XtcReaderActivity.{h,cpp}` (`ProgressFallbackGuard.h`, `BookSettings::INDENT_BOOK_STYLE = 0xFE`)
   - `PNGdec` ESP ROM CRC-32 + S3 SIMD include guard (`#4960`)
   - Per-board `gen_i18n.py --strip-unused` integration (`#4852`)
3. Run formatting wrapper on a host with `clang-format >= 21`:
   - `./bin/clang-format-fix -g` (original VM only had `clang-format` 18.1.3, so edits were hand-formatted).
4. Re-check flash/IRAM/DRAM headroom and `./scripts_local/check-partitions.sh` (especially `picco` at `0xE0000`).

### Task B — Stage D1 On-Device Hardware Benchmark Spike (Gates D2 & D3)

1. Install RISC-V bare-metal toolchain if rebuilding the `.xapp` bundles:
   ```bash
   sudo apt-get install -y gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf picolibc-riscv64-unknown-elf
   ```
2. Build the three Stage D1 `.xapp` bundles from `XSlate-Apps` (`feat/dessen-stage-d1`):
   ```bash
   DESSEN_SDK=/path/to/dessen/sdk ./sdk/build_dessen.sh games/go       out/go.dvm       out/go-dessen.xapp
   DESSEN_SDK=/path/to/dessen/sdk ./sdk/build_dessen.sh apps/sketchpad out/sketchpad.dvm out/sketchpad-dessen.xapp
   DESSEN_SDK=/path/to/dessen/sdk ./sdk/build_dessen.sh apps/daybook   out/daybook.dvm   out/daybook-dessen.xapp
   ```
3. Extract or copy each bundle onto the SD card (`/.crosspoint/apps/games/<id>/` or `/.crosspoint/apps/apps/<id>/`; `XAppManifest` auto-detects Dessen runtime/entry).
4. Flash `x4pro` (and `sticky` if available) and measure on device:
   - Cold launch latency vs WASM baseline.
   - Internal DRAM & PSRAM free/largest-block before, during, and after app execution (confirm no leaks across repeated open/exit).
   - `go`: AI turn latency (`35.8M` host inst — verify responsiveness on ESP32-S3 at 240 MHz!), `go_v2.sav` persistence.
   - `sketchpad`: touch stream (`xs_touch_pop`), fast/partial refresh, `index.bin` + `sketch_00.bmp` save & reload.
   - `daybook`: `sleep-agenda.txt` generation and sleep-screen handoff, `xs_text_input` keyboard if invoked.
   - Both portrait and landscape orientations + clean exit back to Shelf.

### Task C — EinkBoy On-Device Verification

Flash `feat/upstream-sync-handoff` and spot-check:
1. MBC3 RTC cart (`0x10`, e.g., Pokémon Gold/Silver): set clock, save, power off / reboot, confirm clock catches up across power-off; also verify a RAM-less `0x0F` cart doesn't crash on `0xA000` reads.
2. DMG game: confirm smooth pacing and zero regressions from `frame_skip = 1` / `frame_skip_count`.
3. Save-state slots 1–3: save, mutate state, reload across slots, verify `.st1`–`.st3` persist across reboot, verify safe resume guard does not clobber `.sav` if exited before frame 1.
4. Pause menu & Settings layout on `480×800`: verify all 9 pause rows (`EXIT EINKBOY` visible) and all 12 in-game settings rows (`VIDEO SCOPE` visible) render with zero clipping.
5. `CLEANING: SCENE`: verify major screen transitions trigger `HALF_REFRESH` with 1.5s cooldown (no 60s timer firing).
6. Per-game `.video` overrides: toggle `VIDEO SCOPE` → `THIS GAME`, change a video setting, verify `<romPath>.video` is written, reset to match global and verify `<romPath>.video` is removed.

### Task D — Stage D2: Migrate Remaining `XSlate-Apps` & Cut Over `AppStoreActivity` (Gated on Task B)

Only start **after** Task B passes hardware parity:
1. Migrate & smoke-test the remaining 26 apps in `glintux/XSlate-Apps` (29 total):
   - `apps/` (4): `daily-quote`, `daybook` (done D1), `sketchpad` (done D1), `unit-converter`
   - `games/` (25): `battleship`, `connect-four`, `connections`, `dungeon`, `forehead` (uses IMU `84 accel`), `go` (done D1), `hearts`, `hex`, `insider`, `jaipur`, `knucklebones`, `murdle`, `picross`, `pipkin-lift`, `sea-salt`, `sudoku`, `tabletop`, `toy-battle`, `train-tracks`, `trivia`, `underhand`, `wavelength`, `wordle`, `xapp-demo`, `yahtzee`
2. Pay special attention to apps using LinkPlay (`176–184`), keyboard (`173`), WiFi/HTTP (`fetch`), and IMU (`forehead`, upstream `84 accel`).
3. Update `XSlate-Apps/sdk/build_dessen.sh` default `DESSEN_SDK` (remove hardcoded `/home/antigravity/...` path) and catalog packaging (`catalog.json` / `.xapp` runtime metadata).
4. Update `src/apps_local/runtime/AppStoreActivity.{h,cpp}` to install/promote Dessen `.xapp` bundles (and handle migration/coexistence for users with installed WASM bundles).
5. If `glintux/dessen` `xslate/ext-v1` changes, re-run `tools/gen_api.py` and re-vendor into `XSlate/lib/dessen/{vm,sdk,freeink}/`.

### Task E — Stage D3: Retire `wasm3` (Gated on Task D)

1. Remove `lib/wasm3/`, `src/apps_local/runtime/WasmAppActivity.{h,cpp}`, and WASM branches from `Shelf.cpp` / `XAppManifest.{h,cpp}` (keep manifest error handling for old `.wasm` packages so users get a clear reinstall/update prompt).
2. Measure flash & DRAM savings on `x4pro`, `sticky`, and `picco`.
3. Run full test suite & partition check.

### Task F — Phase 6 Watchlist (Unmerged Upstream PRs — Re-check Before Porting)

Do **not** port while open. Re-check status via `gh pr view`:

- **`Free-Ink/freeink-sdk`**
  - `#324` — `perf(ssd2677): defer power-off waits on fast Picco B/W page turns & implement preparePowerOn()`
  - `#323` — `fix(display): harden X4 Pro DMA transfers, UC8179 partial refresh, and panel refresh state`
  - `#322` — `Clear EN_HIZ on the Picco's AW32001 charger so it accepts USB power`
  - `#321` — `fix(battery): give the X4 Classic's gauge its own battery profile`
  - `#320` — `fix(ble): no extra key from a keyboard with a constant report byte`
  - `#312` — `FreeInkUI: add FONT_READER slot and TextStyle::italic`
  - `#305` — `feat(display): add new display driver (squid) for parallel panels and use it on the Metalio e-ink 4 plus`
  - `#297` — `fix(display): ghosting on the Xteink X3 and X4`
  - `#284` — `fix(ssd2677): show Picco text anti-aliasing with the ink, not after it`
- **`crosspoint-reader/crosspoint-reader`**
  - `#5003` — `feat: add plugin actions to EPUB text selection`
  - `#5001` — `feat: add .inkfont vector font format`
  - `#5000` — `fix: drop blank lines at the top of a page`
  - `#4997` — `feat: SD Modules - read PDF, markdown, mobi/awz and fb2`
  - `#4993` — `feat: freeink font`
  - `#4991` — `feat: add a screen alignment page for panels mounted off-centre`
  - `#4989` — `feat: say when a page has no links or footnotes`
  - `#4984` — `feat: add Dictionary to the power button actions`
  - `#4982` — `fix: add superscripts to latin-ext fonts`
- **`Free-Ink/dessen`** (safe to merge upstream `0–159` ABI updates without colliding with `xslate_ext.api` `160–184`!)
  - `#26` — `feat: Expose an optional launch context to apps`
  - `#23` — `feat: add DSN_FONT_READER font slot and DSN_TEXT_ITALIC flag`
  - `#20` — `feat: show a download's progress with dsn_fetch_progress`
  - `#9` — `feat: expose optional touch swipe origins`
  - `#8` — `feat: support periodic application timer events`
  - `#7` — `feat: add QR bitmap generation service`
  - `#6` — `feat: expose fixed-size font slots`
  - `#5` — `feat: add generic framebuffer screenshot and filesystem rename primitives`
- **`uxjulia/CrossInk`**
  - Previously deferred `#1066` returned `Could not resolve` on 2026-12-29 (open PR list is currently empty); re-check recent `CrossInk` commits only if desired.

### Task G — Final Integration

Once Tasks A–C pass (and optionally D–F as desired), open PRs targeting:
- `glintux/freeink-sdk`: keep `xslate/sdk` updated (or merge as appropriate for `.gitmodules`).
- `glintux/dessen`: `xslate/ext-v1` (long-lived fork branch rebased/merged from `Free-Ink/dessen` `master`).
- `glintux/XSlate-Apps`: `feat/dessen-stage-d1` (and follow-up Stage D2 PR) → `main`.
- `glintux/XSlate`: `feat/upstream-sync-handoff` → `xslate` (or cherry-pick phase-by-phase). Note: `SECTION_FILE_VERSION` (`84`) and `CLIX_FOLD_VERSION` (`6`) will trigger one-time cache rebuilds on first boot.

---

## 5. Known Technical Gotchas & Pre-existing Baseline Issues

### Resolved Gotchas (Do Not Regress)
- **No bare-metal `libstdc++.a` on Ubuntu 24.04:** `XSlate-Apps/sdk/build_dessen.sh` uses freestanding headers in `sdk/dessen_cxx/` + pure-`rv32im/ilp32` `picolibc` with `--defsym=vfprintf=__i_vfprintf --defsym=vfscanf=__i_vfscanf` and `la tp, __tls_base` in `xslate_crt0.S`.
- **picolibc ILP32 `__INT32_TYPE__` is `long int`:** `sdk/dessen_cxx/algorithm` carries a `clamp(long, int, int)` overload; `sdk/dessen_cxx/cctype` `#undef`s `tolower` etc. macros; `sdk/dessen_cxx/string` includes `<cctype>` and implements 3/4-arg `compare()`.
- **`freeink::ui::Color` enum:** `Transparent=0, White=1, LightGray=2, DarkGray=3, Black=4`.
- **Dessen `fs_write` ABI:** returns `0` on success (not byte count). Verified in both `DessenAppActivity.cpp` and `test/dessen_runtime/`.
- **`BookSettings::USE_GLOBAL == 0xFF` collision:** `BookSettings::INDENT_BOOK_STYLE = 0xFE` maps to/from `PARAGRAPH_INDENT_BOOK_STYLE = UINT8_MAX` in `setParagraphIndentSpaces()` / `effectiveParagraphIndentSpaces()`.
- **`HalClock::localTime()` vs `std::time(nullptr)`:** `HalClock` polls every 10s without a mutex, so `EinkBoyActivity::readWallEpoch()` prefers thread-safe `std::time(nullptr)` (`> 1600000000`, seeded by `HalClock::begin()`) and falls back to `halClock.localTime()` only on non-simulator when system time is unset.
- **EinkBoy MBC3 double-ticking:** `EinkBoyActivity::runEmulation()` clears `rtc_count` (`walnut_cgb_clear_rtc_counter(cgb)` / `gb->counter.rtc_count = 0`) after host catch-up so internal cycle ticking does not double-advance RTC registers.
- **WalnutCGB `rtc_latched.bytes[5]` OOB reads:** All 7 `cart_ram_bank >= 0x08` sites in `lib/WalnutCGB/src/walnut_cgb.h` (including 16-bit and 32-bit readers) now bound-check `<= 0x0C` and avoid `+1/+2/+3` array overreads.
- **CrossPoint `#4940` i18n:** `STR_BOOK_S_STYLE` already existed in `lib/I18n/translations/*.yaml`.

### Pre-existing Unrelated Baseline Failures (Not Caused by Phases 0–5)
- `host-tests/picco`, `host-tests/brand`, `host-tests/docsclaims`, `host-tests/settingsorder` fail on base.
- `host-tests/ui/run.sh` has 37 unrelated failures (`"GAMES"`/`"APPS"` band-text vs `[384,23 30x30]` / `[384,28 30x30]` chip overlap and `test_ui.cpp:11529–11607`). All EinkBoy screen checks pass.
- `./scripts_local/check.sh --tests` hangs around `fittedtitle`; use CMake `ctest --test-dir test/build --output-on-failure` + targeted `host-tests/<suite>/run.sh` instead.
