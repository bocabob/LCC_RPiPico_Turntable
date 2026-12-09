# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

See [../LCC_RPiPico_Common/LCC_NODE_STANDARD.md](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md) for cross-project conventions (toolchain, board versioning, dual-core contract, CDI/EEPROM handling, naming). This file documents only what is specific to this node.

## Build Environment

- **IDE**: Arduino IDE (primary) or VSCode with Arduino extension
- **Board**: Raspberry Pi Pico 2 (`rp2040:rp2040:rpipico2`) using [Philhower's RP2040 package](https://github.com/earlephilhower/arduino-pico#installation) — NOT the Mbed package
- **C++ Standard**: gnu++17
- **Build config**: [sketch.yaml](sketch.yaml) (4MB flash, optimization: small). In the IDE, Tools > Flash Size must be "4MB (Sketch: 2MB, FS: 2MB)": `node_firmware.cpp` stops the build otherwise (§10.1)
- **Board family/revision**: `LCC_BOARD_NODE_V30` (`ProjectConfig.h`), the generic v3.0 Node board, is current, with the breakout chosen in `NodeConfig.h`. Build both breakouts before committing (the other one in a copy, not by editing `NodeConfig.h`). The `STEPPER` family (`LCC_BOARD_STEPPER_V24`–`V295`) is **legacy and frozen** per the standard's §4: do not add new `STEPPER` board revisions
- **Node Standard revision**: 33 (`StandardVersion.h`); SNIP software version 33.1 (§7.3). `CDI.xml`'s `<softwareVersion>` mirrors it, so a new patch or revision changes both and regenerates `_cdi_data[]`

Required libraries (install via Arduino Library Manager):
- `ACAN2517` by Pierre Molinaro — CAN transceiver (MCP2517/18)
- `AccelStepper` — local customized copy in `src/application_drivers/` (do not replace with stock library)
- `TFT_eSPI`, `I2C_eeprom`, `NeoPixelBus`, `Wire`; the firmware upgrade uses the core's `LittleFS` and `PicoOTA`

There are no automated tests. Manual testing uses serial console commands in `loop()`:
- `clear` (NVM to 0x00) and `erase` (factory reset): whole words, confirmed with `'Y'` and followed by a reboot (`LCC_NODE_STANDARD.md` §11, Rev 32); `'i'` reset to CDI defaults, `'p'` toggle message logging, `'m'` toggle config memory logging, `'x'` load app defaults, `'z'` re-apply config values from NVM
- `'f'` the firmware image's identity and CRC-32 and the upgrade's state; `'w'` the watchdog's state and the longest turn of each loop; `'W0'`/`'W1'` stop `loop()`/`loop1()` on purpose to test the watchdog

## Architecture

This is an **OpenLCB (LCC) node** controlling a model railroad turntable via stepper motor, with a TFT touch display (1024×600 RA8876 on the SPI breakout, 800×480 SSD1963 on the parallel one), NeoPixel lighting, roundhouse door sync, and CAN bus networking.

### Dual-Core Structure

The Pico runs two cores:
- **Core 0** (`setup()`/`loop()`): OpenLCB protocol, CAN comms, event handling, UI
- **Core 1** (`setup1()`/`loop1()`): timing-critical stepper motor control

### Key Module Responsibilities

| File | Role |
|---|---|
| [LCC_RPiPico_Turntable.ino](LCC_RPiPico_Turntable.ino) | Main sketch entry point, OpenLCB node init, serial CLI |
| [Turntable.cpp](Turntable.cpp) | Stepper movement, homing via Hall sensor, phase relay switching, calibration |
| [UserInterface.cpp](UserInterface.cpp) | TFT rendering, touch input, track matrix display, turntable diagram |
| [callbacks.cpp](callbacks.cpp) | OpenLCB event handlers (consumed/produced), 100ms timer, CAN rx/tx |
| [config_mem_helper.cpp](config_mem_helper.cpp) | I2C EEPROM config storage, CDI-driven memory map; `static_assert`s `config_mem_t` against `cdi_layout.h` |
| [cdi_layout.h](cdi_layout.h) | Generated from `CDI.xml` by `cdi_to_c_array.py --layout`; never edited by hand |
| [node_firmware.cpp](node_firmware.cpp) | Firmware upgrade over LCC (§10.1): image checks, identity marker, console `f` |
| [node_watchdog.cpp](node_watchdog.cpp) | Hardware watchdog over both loops (§8.1), console `w`/`W0`/`W1` |
| [src/pico/rpi_pico_can_drivers.cpp](src/pico/rpi_pico_can_drivers.cpp) | This node's CAN driver (§10.2): the controller reset, a TX FIFO of 10, frames dropped when no node acknowledges; not vendored library code |
| [BoardSettings.h](BoardSettings.h) | All hardware pin definitions |
| [TTvariables.h](TTvariables.h) | Global state structs (`_Tracks[]`, `_Doors[]`, `_Strings[]`, etc.) |

### Configuration Memory

Config is stored in external I2C EEPROM, laid out by [CDI.xml](CDI.xml), the one source of the layout (§7, Rev 33):
- **A `CDI.xml` change regenerates two files** with `cdi_to_c_array.py`: `_cdi_data[]` in `openlcb_user_config.c` (splice the rows) and [cdi_layout.h](cdi_layout.h) (written whole). Change `config_mem_t` to match: the `static_assert`s in `config_mem_helper.cpp` stop the build until struct and CDI agree.
- **The CDI's part ends at 2162** (`CDI_SPACE_253_END`). After it, `config_mem_t` keeps the node's own state: the event states, `Tracks[]` (worked out from the CDI at boot), `References[]` (calibration's reference positions), `Lights[]`, `CurrentTrack`, `BridgeOrientation` and `MemVersion`.
- **Bump `EEPROM_VERSION`** (`BoardSettings.h`) with a layout change. For a change that only appends settings at the end, `EEPROM_VERSION_APPENDED_FROM`/`EEPROM_APPENDED_ADDR` keep the configuration (§7.1); the fields after the CDI's part then move up and get the defaults, `References[]` included, so the reference positions must be found again.
- [Documentation/](Documentation/)'s `config_mem_map.h`, `config_mem_reset.c` and `openlcb-config-2026-01-30.xml` are history: Rev 33 replaced them with the check above. Don't regenerate them.

Config structures use `#pragma pack(push, 1)` for exact memory layout.

**Protected NVM identity block** (standard §7.1) is implemented:
`NodeIdentity.h`/`.cpp` read/write a 12-byte block above `CONFIG_MEM_SIZE`
(now `32704`, down from `32768`, freeing 64 reserved bytes). On boot, if the
block isn't provisioned, the node falls back to the legacy hardcoded
`NODE_ID_DEFAULT` for that session and logs a warning — it does not halt.
Provision a permanent ID with the serial `'N<12 hex digits>'` + `'Y'` confirm
commands.

**v3.0 board support**: `LCC_BOARD_NODE_V30` (generic Node board) is now
selectable in `ProjectConfig.h`, with breakout combinations chosen in
`NodeConfig.h`:
- `TURNTABLE_BREAKOUT_SPI_TMC2209` — SPI display + cap touch on I/O-1,
  TMC2209 stepper breakout on I/O-2.
- `TURNTABLE_BREAKOUT_PARALLEL_TMC2209` — parallel display + cap touch
  (I/O-1), touch/sensors/stepper/NeoPixel combo card (I/O-2), display
  control D_WR/D_D-C (I/O-3 Pin2/Pin5, via the new
  `display_configs/DisplayConfig_SSD1963_parallel_v30.h`). Uses gp28 for
  D_D/C, which is shared with `GOLD_BUTTON_PIN` — Gold button is unavailable
  on this combo, same pattern as `STEPPER_DIR_PIN`/`BLUE_BUTTON_PIN` sharing
  gp5 on both combos.

### Key Data Flow

1. **Track selection**: LCC consumed event → `callbacks.cpp` → `moveToPosition()` in `Turntable.cpp` → AccelStepper → relay phase switch
2. **Touch input**: touch press → `HotSpotBox()` → `touchCommand()` → turntable move or settings change
3. **Homing**: Hall sensor interrupt → stepper rotation → `fullTurnSteps` calibration → stored to EEPROM
4. **NeoPixel effects**: `ProcessLED()` cycles on/off states (blink, flicker) → `setAccessory()`

### Naming Conventions

- Functions: `camelCase` (`moveToPosition`, `drawTurnTable`)
- Global variables: `camelCase` or `snake_case`
- Structs: `PascalCase` (`TrackAddress`, `npHead`)
- Constants/defines: `UPPER_SNAKE_CASE`

### Important Implementation Notes

- All motor, LED, and calibration logic is **non-blocking** — uses `millis()` timers, never `delay()`
- Hall sensor debounce: 50ms
- Phase switching (relay) is auto-triggered based on configurable step thresholds (`phaseSwitchStartSteps`/`StopSteps`)
- `src/application_drivers/AccelStepper` is a **modified local copy** — do not replace with the Arduino library version
- **Vendored OpenLcbCLib** (`src/openlcb/`, `src/drivers/canbus/`, upstream `76957356`): don't change it to suit this node; a genuine library error is the one exception, under §10's rules (minimal, marked, ledger in `upstream_fixes/README.md`, sent upstream when the user says so). `src/pico/` and `src/application_drivers/` are this node's own code.
- **The watchdog resets the board 3 s after either loop stops** (§8.1; armed on Turntable by the user's decision, 2026-12-08: a reset during a move stops the bridge, and the boot homes it again). Anything new that stays in one turn of `loop()` or `loop1()` for over a second must call `NodeWatchdog_feed()` as it goes; the direct EEPROM accesses in `config_mem_helper.cpp` already do (each pauses 10 ms before and after, so the wipes take over 10 s). Console `w` shows the longest turn of each loop: page redraws on Core 0, homing and calibration on Core 1.
- **Firmware upgrade:** `NodeFirmware_hold()` in `callbacks.cpp` holds the turntable from Freeze until the reboot, or until the upgrade ends without one: `TurntableCallback()` and `touchIO()` act on nothing but a track's occupancy (`Callbacks_firmware_hold()`); a move under way finishes. The image's identity marker comes from `NODE_SNIP_MANUFACTURER`/`NODE_SNIP_MODEL` (`openlcb_user_config.h`) and `NODE_FIRMWARE_BOARD` (`BoardSettings.h`, which names the breakout), so a build that changes any of them is refused over LCC by a node still running the build before it: load that one over USB.
