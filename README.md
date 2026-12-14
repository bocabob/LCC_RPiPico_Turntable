# LCC_RPiPico_Turntable

An OpenLCB (LCC) node for a model railroad turntable, running on a Raspberry Pi Pico /
Pico 2 (v3.0 generic Node board). It drives a stepper motor to position the bridge,
auto-homes via Hall sensors, switches track phase via relays, and provides a full-color
touch display for local control. It also consumes door-state events from a companion
Roundhouse node to keep the display synchronized, and displays the LCC fast clock.

This project is part of a family of node firmwares sharing a common platform — see
[`LCC_RPiPico_Common/LCC_NODE_STANDARD.md`](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md)
for the cross-project conventions this README assumes, and
[`LCC_RPiPico_Common/CLAUDE.md`](../LCC_RPiPico_Common/CLAUDE.md) as the entry point for
Claude Code sessions working across the family.

**Node ID range:** `05.01.01.01.94.xx` — assigned to Bob Gamble / Southern Piedmont

---

## Safety

This is a hobby project, not a certified product. It has had no FCC or other compliance testing,
it is not a toy, and it comes with no warranty ([LICENSE](LICENSE)). Build and run it at your own
risk.

- **Power:** use listed (UL or ETL) supplies, and fuse each supply's output for the wiring it
  feeds.
- **LCC bus power:** if the node feeds the bus, follow the bus power rules in the
  [Node Standard](https://github.com/bocabob/LCC_RPiPico_Common/blob/master/LCC_NODE_STANDARD.md): inject only from a 9–15 V supply that powers nothing else,
  never from a track, motor or LED supply.
- **USB is for the bench:** flashing and the serial console. A USB cable to a mains-powered PC
  ties the PC's ground to the node's, and through the LCC bus to the layout's, which can create a
  ground loop. On the layout, configure the node over the LCC bus.
- **The bridge moves by itself.** It homes itself and turns on LCC events sent from anywhere on
  the layout. Keep fingers, tools and rolling stock clear of the pit while the node is powered.
- **The stepper driver and motor run hot** at their set current. Mount them where they can shed
  heat and nothing nearby can melt.
- **The phase relays switch the bridge track's power.** Wire them, and the bridge feeds, for the
  track's full current.
- **Do not leave it running unattended.**

---

## Features

- **OpenLCB (LCC) node** — full CAN bus integration using the MustangPeak OpenLcbCLib
- **Stepper motor control** — TMC2209 breakout (driven in STEP/DIR mode), configurable
  micro-stepping, acceleration/deceleration via a locally-modified `AccelStepper`
- **Automatic homing** — Hall effect sensor on the home position; bridge position
  sensor for 180° awareness
- **Automatic phase switching** — relay(s) invert track polarity based on bridge angle
  (configurable `AUTO` or `MANUAL`)
- **Up to 20 tracks** — individual Front/Back/Occupancy/RailCom event IDs per track
- **Roundhouse door sync** — consumes paired `DoorOpen`/`DoorClose` command+feedback
  events from the Roundhouse node; door status shown on the display, resynced live on
  every confirmed move and again at LCC login
- **Live bridge animation** — bridge redraws every 1° of stepper rotation during movement
- **LCC Fast Clock consumer** — fast clock displayed on-screen via a compiled-in
  anti-aliased smooth font, survives page redraws and bridge animation
- **NeoPixel bridge lighting** (optional)
- **Persistent state** — track positions, step count, current track, bridge orientation
  stored in external I2C EEPROM (§7 of the Node Standard)
- **Deferred EEPROM writes** — state changes coalesce into a single write ~3 seconds
  after the last event
- **Protected node identity** — node ID survives config wipes/EEPROM_VERSION bumps;
  provisioned via the serial `N`/`Y` command pair (§7.1 of the Node Standard)
- **Factory reset gesture** — hold Blue+Gold for 2s at boot to wipe config to CDI
  defaults without a serial connection (§7.2)
- **Firmware upgrade over LCC** (JMRI's "Download Firmware"). The new image is checked
  before anything is flashed: this product, this board and breakout, a `.bin`, every byte in its
  place (Node Standard §10.1). The turntable takes no new command while it arrives. See
  [Firmware Upgrade](#firmware-upgrade) below.
- **Hardware watchdog** over both cores: a hung `loop()` or `loop1()` resets the board
  within 3 s, and the next boot says which loop stopped (§8.1). A reset during a move stops the
  bridge where it is, and the boot homes it again.
- **Settings kept across appended settings**: a version that only adds settings at the end
  of the CDI keeps the configuration (§7.1)
- **Serial CLI** for NVM management and diagnostic logging
- **Dual-core operation** — Core 0 handles LCC/CAN/display/touch; Core 1 drives the
  stepper in real time

---

## Board Support

The active hardware target is the **v3.0 generic Node board** — the `STEPPER` family
(v2.4–v2.95, integrated stepper+display) is legacy and frozen; new work uses the Node
board plus a breakout combination. See the Node Standard's §4 (Board Versioning) and
§6 (Breakout Board Catalog) for the full family history.

Edit [`ProjectConfig.h`](ProjectConfig.h) — the **single source of truth** for board
selection:

```cpp
#define LCC_BOARD_NODE_V30       // v3.0 generic NODE board — pick breakout combo in NodeConfig.h
```

[`NodeConfig.h`](NodeConfig.h) then selects exactly one breakout combination:

| Define | Combo | Display | Status |
|---|---|---|---|
| `TURNTABLE_BREAKOUT_SPI_TMC2209` | **Active** | RA8876/LT7381 SPI, capacitive touch, on I/O-1; TMC2209 on I/O-2 | Built and hardware-tested |
| `TURNTABLE_BREAKOUT_PARALLEL_TMC2209` | Alternate | SSD1963 8-bit parallel, capacitive touch, on I/O-1/2/3; TMC2209 combo card | Implemented, less-tested |

`BoardSettings.h` dispatches to `board_configs/BoardPins_Node_v30.h` for physical pin
topology, then `NodeConfig.h` maps that topology to functional signal names for
whichever combo is selected — see the Node Standard §3 for this layering pattern.

---

## Hardware — v3.0, SPI + TMC2209 combo (active)

| Component | Details |
|---|---|
| **MCU** | Raspberry Pi Pico / Pico 2, v3.0 generic Node carrier board |
| **CAN controller** | MCP2517/2518FD on SPI0 (gp0–4) — fixed-function on the Node board |
| **EEPROM** | 24LC256 (32 KB) on I2C1 (gp6/7), address `0x50` |
| **Stepper driver** | TMC2209 breakout on I/O-2, STEP/DIR mode (`STEPPER_DRIVER = A4988_INV`) |
| **Display** | RA8876/LT7381, SPI1 via I/O-1, 1024×600 |
| **Touch controller** | Capacitive, I2C0 (Wire) via I/O-1 pins 7/8 |
| **NeoPixel** | I/O-2 pin 7 |
| **Buttons** | Blue = gp5 (shared with `STEPPER_DIR_PIN` — unavailable on this combo), Gold = gp28 |

### Pin Assignments (SPI + TMC2209 combo)

| Signal | GPIO | Connector |
|---|---|---|
| CAN (MCP2517/18 SPI0) | gp0–4 | fixed |
| EEPROM I2C1 (SDA/SCL) | gp6/gp7 | fixed |
| Display SDI/CS/SCK/SDO (SPI1) | gp8/9/10/11 | I/O-1 pins 1–4 |
| Touch SDA/SCL (I2C0) | gp12/13 | I/O-1 pins 7/8 |
| Display/Touch RST (shared) | gp14 | I/O-1 pin 9 |
| Bridge sensor | gp18 | I/O-2 pin 3 |
| Home sensor | gp19 | I/O-2 pin 4 |
| NeoPixel | gp20 | I/O-2 pin 7 |
| Stepper Enable | gp21 | I/O-2 pin 8 |
| Stepper Step | gp22 | I/O-2 pin 9 |
| Stepper Direction / Blue Button (shared) | gp5 | I/O-2 pin 10 |
| Gold Button | gp28 | I/O-3 pin 5 |

See [`NodeConfig.h`](NodeConfig.h) for the authoritative, commented mapping (including
the alternate parallel-display combo), and the Node Standard's §6.1 for the shared-pin
gotchas found during v3.0 bring-up (shared `DISPLAY_RST`/`TOUCH_RST` resetting the
display controller; a stray-CDI-text bug from an unbounded `CurrentTrack` array index).

---

## LCC Node Identity

The node's LCC node ID is **not** a hardcoded `#define` — it lives in a protected NVM
region that survives config wipes and `EEPROM_VERSION` bumps (Node Standard §7.1). On
an unprovisioned board it falls back to a legacy default and prints a warning:

```cpp
#define NODE_ID_DEFAULT 0x050101019419   // fallback only — provision a real ID below
```

Provision (or re-provision) a node over serial, two-step with confirmation. Type the ID's 12 hex
digits as JMRI shows them, with dots, or together (`N050101019419`); colons, dashes or spaces
between them work too. Check the ID in the reply before you type `Y`:

```
N05.01.01.01.94.19   → node replies "Confirm with 'Y' to write node ID 05.01.01.01.94.19"
Y                    → node writes the identity block and reboots
```

---

## Dependencies

Install the following via **Arduino Library Manager** or manually:

| Library | Purpose |
|---|---|
| `ACAN2517` by Pierre Molinaro | MCP2517/2518 CAN transceiver driver |
| `TFT_eSPI_RA8876` (modified TFT_eSPI fork) | Display driver for the SPI RA8876/LT7381 combo |
| `RA8876_RP2040` | Native RA8876 driver — required only if `DISPLAY_DRIVER_RA8876_NATIVE` is selected |
| `I2C_eeprom` by Rob Tillaart | EEPROM read/write (`USE_TILLAART`) |
| `NeoPixelConnect` | NeoPixel bridge lighting |
| `LibPrintf` | `printf()` support over Serial |
| `PicoOTA` | Over-the-air firmware update (Philhower core) |
| `LittleFS` | Flash filesystem for OTA image staging |
| `Wire`, `SPI` | Built into the Arduino core |

**Local libraries (do not replace with stock versions):**

| Library | Location | Notes |
|---|---|---|
| `AccelStepper` | `src/application_drivers/AccelStepper.cpp/.h` | Modified local copy with Pico-specific changes |
| `my_bb_captouch` | `src/application_drivers/my_bb_captouch.cpp/.h` | Modified `bb_captouch` — configurable Wire instance, RP2040-compatible |

The OpenLCB stack (`src/openlcb/`, `src/drivers/canbus/`) is vendored as the
MustangPeak OpenLcbCLib, upstream `76957356` (taken 2026-12-07). Don't change it to suit this
node: do that in `callbacks.cpp` or the node's own code (Node Standard §10). The one exception
is a genuine error in the library. Its fix is kept minimal, marked in the code with a dated
comment, listed in an `upstream_fixes/README.md` ledger and sent upstream as a suggested fix.
This node has none yet. `src/pico/` (the CAN driver there follows §10.2) and
`src/application_drivers/` (above) are this node's own code, not the library's.

> **Board package:** Use [Earle Philhower's RP2040 package](https://github.com/earlephilhower/arduino-pico#installation) — **not** the Mbed package.
> Board target: `rp2040:rp2040:rpipico2`

---

## Build Configuration

See [`sketch.yaml`](sketch.yaml) for the full settings arduino-cli uses. The Arduino IDE doesn't read that file, so set Flash Size and Optimize under **Tools** there:

- Flash Size: **4MB (Sketch: 2MB, FS: 2MB)**. Firmware upgrade over LCC stages the new image in
  that 2 MB filesystem; a build without it stops with an `#error` (§10.1)
- Optimization: `Small`
- C++ standard: `gnu++17`

The SNIP software version is `"<standard revision>.<patch>"` (§7.3), now **33.1**: Node
Standard Rev 33 (`StandardVersion.h`), patch 1 (`NODE_SOFTWARE_VERSION_STR` in
`openlcb_user_config.h`). `CDI.xml`'s `<softwareVersion>` must say the same.

When switching the SPI-combo's display driver between `DISPLAY_DRIVER_RA8876_TFTESPI`
and `DISPLAY_DRIVER_RA8876_NATIVE`, also check `TFT_eSPI_RA8876/User_Setup_LCC_Active.h`
in the library folder matches — Arduino IDE compiles library sources independently of
the sketch directory, so the library needs its own selector file.

---

## Firmware Upgrade

The node takes a new firmware image over LCC, through JMRI's OpenLCB "Download Firmware" tool
(Node Standard §10.1, `node_firmware.*`). The node ID and the configuration live in the EEPROM,
and an upgrade leaves them.

- **The turntable holds still.** From the start of an upgrade until the reboot, or until it ends
  without one, the turntable takes no new move and no other command, from LCC or the touch
  screen; the console says so for each one. A move already under way finishes. A track's
  occupancy, RailCom and the doors' states still reach the display (`NodeFirmware_hold()` in
  `callbacks.cpp`).
- **The image** is the `.bin` of a build of this sketch, for the same board in `ProjectConfig.h`
  and the same breakout in `NodeConfig.h`, with Flash Size "4MB (Sketch: 2MB, FS: 2MB)". In the
  Arduino IDE, Sketch > Export Compiled Binary writes it to the sketch's `build/` folder;
  arduino-cli leaves it in its build folder.
- **Checked before anything is flashed.** Every image carries an identity marker, for this
  build:
  `LCCFW1|Gamble|Turntable Controller|board=node-v3.0-parallel-tmc2209|chip=pico2|hw=3.0|sw=33.1|built=...`
  (`board=node-v3.0-spi-tmc2209` for the SPI breakout). The image is refused, nothing is flashed,
  and the node says why on the console and carries on as it was, when:
  - it has no marker (another product, or a build from before the check), or its marker names
    another product, board, breakout or chip. The versions may differ either way;
  - it is a `.uf2` or an `.elf`;
  - a write left a hole or an overlap (a resend of bytes already taken is fine);
  - the session stopped: 30 s with no write ends it.
- **Offered only with room.** The node offers the upgrade only when LittleFS mounts with room
  for an image (this one's size plus a quarter). Otherwise it leaves the protocol out and says so
  at boot.
- **Which image runs.** The boot prints the marker and the CRC-32 of the running image, which
  equals the CRC-32 of the `.bin` that was loaded. Console `f` shows both, with the upgrade's
  state. To get a `.bin`'s CRC-32:

  ```
  py -c "import sys, zlib; print('%08x' % zlib.crc32(open(sys.argv[1], 'rb').read()))" LCC_RPiPico_Turntable.ino.bin
  ```

---

## Configuration Memory (CDI)

Node configuration (track count, track positions, step count, home track, door count,
event IDs, etc.) is stored in external EEPROM and described by [`CDI.xml`](CDI.xml).
Edit it with any LCC configuration tool (e.g. JMRI's PanelPro) over the LCC bus.

`CDI.xml` is the one source of the layout. Whenever it changes, regenerate both files made
from it with [`LCC_RPiPico_Common/cdi_to_c_array.py`](../LCC_RPiPico_Common/cdi_to_c_array.py)
(Node Standard §7):

```
py ../LCC_RPiPico_Common/cdi_to_c_array.py CDI.xml -o out.txt
py ../LCC_RPiPico_Common/cdi_to_c_array.py CDI.xml --layout -o cdi_layout.h
```

- `_cdi_data[]` in `openlcb_user_config.c`, the CDI the node serves: splice the byte rows
  from `out.txt` between `static const uint8_t _cdi_data[] = {` and `};`, keeping the lines
  around them. Don't edit the array by hand.
- `cdi_layout.h`, written whole: where each segment and element of the CDI starts.
  `config_mem_helper.cpp` `static_assert`s `config_mem_t` against it, so a struct that no
  longer matches the CDI does not compile. `Documentation/`'s generated files from 2026-01-30 are
  kept as history only.

The CDI's part of `config_mem_t` ends at 2162 (`CDI_SPACE_253_END`). After it the node keeps
its own state, which no configuration tool sees: the event states, `Tracks[]` (worked out from
the CDI's track positions at boot), `References[]` (the reference positions found by
calibration), the lights, the current track and the bridge's orientation.

A change to the layout bumps `EEPROM_VERSION` in `BoardSettings.h`, and the next boot writes the
defaults over the configuration. A change that only appends settings at the end of the CDI can
keep it instead: see `EEPROM_VERSION_APPENDED_FROM` and `EEPROM_APPENDED_ADDR` there (§7.1). The
node's own state after the CDI's part still gets the defaults then, so find the reference
positions again after such an upgrade.

---

## Serial CLI Commands

Connect at **115200 baud** (USB, on the bench). Commands common across the node family (Node Standard §11)
plus this project's own:

| Key | Action |
|---|---|
| `h` | Print help |
| `clear` | NVM to `0x00`, then a reboot. Typed whole, confirmed with `Y` within 15 s |
| `i` | Reset NVM to CDI default values |
| `erase` | Factory reset: NVM to `0xFF`, then a reboot that writes the CDI defaults. Typed whole, confirmed with `Y` within 15 s |
| `p` | Toggle LCC message logging |
| `m` | Toggle config memory read/write logging |
| `x` | Load application defaults |
| `z` | Re-apply config values from NVM |
| `f` | Firmware: this image's identity marker and CRC-32, and the upgrade's state |
| `w` | Watchdog: its state, and the longest turn of each loop since the last `w` |
| `W0` / `W1` | Stop `loop()` / `loop1()` on purpose, to test the watchdog: the board resets within 3 s |
| `N` | Provision/re-provision node identity: `N` and 12 hex digits, with or without dots — two-step, confirm with `Y` |

---

## Architecture

The Pico runs two cores (Node Standard §8 dual-core contract):

- **Core 0** (`setup()` / `loop()`): OpenLCB protocol stack, CAN comms, event handling,
  touch input, bridge animation (`updateBridgeAnimation()`), serial CLI
- **Core 1** (`setup1()` / `loop1()`): real-time stepper control (homing, calibration,
  position checking) — never blocks on `delay()`, EEPROM I/O, or CAN traffic
- **Watchdog** (`node_watchdog.*`, §8.1): `loop1()` feeds the chip's hardware watchdog, and
  only while `loop()` is still turning. If either loop stops for 3 s
  (`NODE_WATCHDOG_TIMEOUT_MS`), the board resets, and the next boot says which loop stopped.
  Anything that stays in one turn for over a second calls `NodeWatchdog_feed()` as it goes, as
  the EEPROM accesses in `config_mem_helper.cpp` do (the wipes, and the deferred write of the
  state). The display's page redraws run in one turn: console `w` measures the longest.

Key modules:

| File | Role |
|---|---|
| `LCC_RPiPico_Turntable.ino` | Entry point: board/display selection, node init, event registration, serial CLI |
| `ProjectConfig.h` | Single switch: board macro + display driver macro |
| `BoardSettings.h` | Dispatches to the matching `board_configs/` header; NVM/storage sizing; global tuning constants |
| `NodeConfig.h` | Functional pin layer: breakout combo selection, display geometry, stepper/touch pin mapping |
| `board_configs/BoardPins_Node_v30.h` | v3.0 physical pin topology (current) |
| `board_configs/BoardPins_Stepper_v24/27/29/295.h` | Legacy Stepper-family pin topology (frozen) |
| `DisplayDriver.h` / `.cpp` | Display abstraction (`TT_Display`) across TFT_eSPI and native RA8876 modes; layer compositing helpers |
| `Turntable.cpp` | Stepper movement, homing, calibration, phase switching, LED |
| `UserInterface.cpp` | TFT rendering, touch input, turntable diagram, bridge animation, track/door/fast-clock display |
| `callbacks.cpp` | OpenLCB event handlers, 100ms timer, CAN Rx/Tx, the firmware upgrade's callbacks (passed to `node_firmware.*`) and the turntable's hold during one — the only place consumers/producers are registered (Node Standard §10) |
| `node_firmware.h` / `.cpp` | Firmware upgrade over LCC: staging, the image checks, the identity marker, console `f` (§10.1) |
| `node_watchdog.h` / `.cpp` | Hardware watchdog over both loops, console `w`/`W0`/`W1` (§8.1) |
| `config_mem_helper.cpp` | EEPROM config storage, track/step persistence; `config_mem_t` checked against `cdi_layout.h`; appended settings (§7.1) |
| `cdi_layout.h` | Generated from `CDI.xml` (`cdi_to_c_array.py --layout`): where each CDI segment and element starts |
| `StandardVersion.h` | The Node Standard revision this node follows (33), the first part of the SNIP software version |
| `NodeIdentity.h` / `.cpp` | Protected-NVM node identity block (Node Standard §7.1) |
| `TTvariables.h` | Shared type definitions (`TrackAddress`, `LightAddress`, `npStrings`, `HotBox`) |

### Bridge animation

`updateBridgeAnimation()` runs on Core 0 every iteration and redraws whenever the
stepper has moved ≥1° since the last frame — entirely non-blocking. On TFT_eSPI-family
drivers, the bridge erase (`fillCircle()`) also wipes the track lines and the fast
clock's screen region, so both are explicitly redrawn afterward; on the native RA8876
driver, bridge animation only ever touches Layer 1 (hardware-composited over the
static Layer 0 track background), so nothing needs restoring.

---

## License

- **This project's own files** are under the BSD 2-Clause License, in [LICENSE](LICENSE).
  Until 2026-10-21 the LICENSE file held the GNU GPL-3.0 while this README said BSD 2-Clause;
  copies taken before then keep the GPL-3.0 as well.
- **The firmware image as a whole is AGPL-3.0**, because NeoPixelConnect is; the local
  AccelStepper copy is GPL-3.0. Anyone who passes the image on must offer its complete source
  (THIRD_PARTY_NOTICES.md says what that covers).
- **Third-party code:** [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists every library in
  the firmware, vendored or linked at build time, with its license and notices.
  [licenses/](licenses/) holds the long license texts. Both go with every firmware image.
- The OpenLCB stack is Jim Kueneman's [OpenLcbCLib](https://github.com/JimKueneman/OpenLcbCLib),
  BSD-2-Clause.
