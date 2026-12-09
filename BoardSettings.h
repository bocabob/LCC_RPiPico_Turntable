/*
 *  This is the configuration file for the Raspberry Pi Pico node hardware.
 *  Defines and constants.
 */

// Configuration settings

#ifndef DEFINES_H
#define DEFINES_H

// ProjectConfig.h is the single source of truth for board/driver selection.
// It is included here so that ALL translation units (.cpp files) get the same
// defines through their BoardSettings.h include chain, not just the .ino unit.
#include "ProjectConfig.h"

// #include <cstdint>

#define ARDUINO_COMPATIBLE

// --------------------------------------------
//  Reserved sentinel values for board_configs/ headers.
//  PWR_VCC/PWR_GND/PWR_AGND/PWR_VREF mark connector pins that carry power/
//  ground rather than a GPIO signal. Must be defined before the board
//  dispatch below since board_configs/BoardPins_Node_v30.h uses them.
// --------------------------------------------
#define PWR_VCC     126
#define PWR_GND     125
#define PWR_AGND    124
#define PWR_VREF    123

// --------------------------------------------
//  Board hardware selection
//  Set in ProjectConfig.h — do not define here or in individual .cpp files.
// --------------------------------------------
#if defined(LCC_BOARD_STEPPER_V24)
  #include "board_configs/BoardPins_Stepper_v24.h"
#elif defined(LCC_BOARD_STEPPER_V27)
  #include "board_configs/BoardPins_Stepper_v27.h"
#elif defined(LCC_BOARD_STEPPER_V29)
  #include "board_configs/BoardPins_Stepper_v29.h"
#elif defined(LCC_BOARD_STEPPER_V295)
  #include "board_configs/BoardPins_Stepper_v295.h"
#elif defined(LCC_BOARD_NODE_V30)
  #include "board_configs/BoardPins_Node_v30.h"
  #include "NodeConfig.h"   // breakout selection — see ProjectConfig.h Step 1b
#else
  #error "No board version defined. Set LCC_BOARD_STEPPER_V24, LCC_BOARD_STEPPER_V27, LCC_BOARD_STEPPER_V29, LCC_BOARD_STEPPER_V295, or LCC_BOARD_NODE_V30 in ProjectConfig.h."
#endif

// --------------------------------------------
//  SNIP hardware_version string — derived from the board macro above so it
//  can't drift from the board actually selected. See LCC_NODE_STANDARD.md §7.3.
// --------------------------------------------
#if defined(LCC_BOARD_STEPPER_V24)
  #define BOARD_HARDWARE_VERSION_STR "2.4"
#elif defined(LCC_BOARD_STEPPER_V27)
  #define BOARD_HARDWARE_VERSION_STR "2.7"
#elif defined(LCC_BOARD_STEPPER_V29)
  #define BOARD_HARDWARE_VERSION_STR "2.9"
#elif defined(LCC_BOARD_STEPPER_V295)
  #define BOARD_HARDWARE_VERSION_STR "2.95"
#elif defined(LCC_BOARD_NODE_V30)
  #define BOARD_HARDWARE_VERSION_STR "3.0"
#endif

// The board in the firmware image's identity marker (node_firmware.cpp, Node Standard §10.1). On the v3.0
// Node board it names the breakout too: an image built for the other breakout drives the wrong display, so
// it is refused (LCC_RPiPico_Common/node_backport_plan.md Phase 2). Here, because NodeConfig.h (above) has
// named the breakout by now in every file that includes this one; openlcb_user_config.h is read too early.
#if defined(TURNTABLE_BREAKOUT_SPI_TMC2209)
  #define NODE_FIRMWARE_BOARD "node-v" BOARD_HARDWARE_VERSION_STR "-spi-tmc2209"
#elif defined(TURNTABLE_BREAKOUT_PARALLEL_TMC2209)
  #define NODE_FIRMWARE_BOARD "node-v" BOARD_HARDWARE_VERSION_STR "-parallel-tmc2209"
#else
  #define NODE_FIRMWARE_BOARD "stepper-v" BOARD_HARDWARE_VERSION_STR
#endif

// --------------------------------------------
//  Display config headers — included HERE (sketch root) so that relative paths
//  like "display_configs/..." resolve correctly regardless of which board header
//  set the driver define.  Board headers only set the DISPLAY_DRIVER_* define;
//  they must NOT include the display config directly.
// --------------------------------------------
#if defined(DISPLAY_DRIVER_SSD1963_PARALLEL) || defined(DISPLAY_DRIVER_SSD1963_PARALLEL_V30)
  // No config header included here on purpose, for both v2.4 and v3.0:
  // DisplayDriver.h now uses vanilla <TFT_eSPI.h> for this driver, and
  // TFT_eSPI.cpp is its own translation unit that never sees macros defined
  // only in our sketch (same class of bug as the TFT_eSPI_RA8876 wrapper
  // hang — see DisplayDriver.h comment). Defining USER_SETUP_LOADED + pins
  // here would only configure OUR sketch's view, while the library's own
  // .cpp would silently use a different config — a split-brain mismatch.
  // Instead, tft_setup.h (sketch root) is auto-discovered by TFT_eSPI.h via
  // __has_include for every translation unit, including the library's own
  // .cpp, and branches on LCC_BOARD_NODE_V30 vs not to pick the right pins
  // for whichever board is active. DisplayConfig_SSD1963_parallel*.h are no
  // longer used for this driver.
#elif defined(DISPLAY_DRIVER_RA8876_TFTESPI)
  #include "display_configs/DisplayConfig_RA8876_SPI.h"
// DISPLAY_DRIVER_RA8876_NATIVE: no TFT_eSPI config header needed
#endif

// --------------------------------------------
// Select ONE of these for Non-volatile Memory Storage
// --------------------------------------------
// #define USE_INTERNAL_FLASH_STORAGE
#define USE_I2C_STORAGE

// if using external NVM storage, select ONE of these supported types, otherwise use none
#define EXTERNAL_EEPROM     // if uncommented uses external eeprom, using Adafruit library
// #define EXTERNAL_FRAM         // if uncommented uses externalFRAM, using Adafruit library

// if using external NVM, use either Tillaart library or default to Adafruit library
#define USE_TILLAART       // if uncommented then uses Rob Tillaart EEPROM and/or FRAM library

// --------------------------------------------

// Define the size of the EEPROM chip or use 4096 if using emulated internal flash storage
// #define I2C_DEVICESIZE      65536  // 24LC512
#define I2C_DEVICESIZE      32768  // 24LC256
// #define I2C_DEVICESIZE      16384  // 24LC128
// #define I2C_DEVICESIZE       8192  // 24LC64
// #define I2C_DEVICESIZE       4096  // 24LC32    // this is the size to use for internal FLASH EEPROM emulation
// #define I2C_DEVICESIZE       2048  // 24LC16
// #define I2C_DEVICESIZE       1024  // 24LC08
// #define I2C_DEVICESIZE        512  // 24LC04
// #define I2C_DEVICESIZE        256  // 24LC02
// #define I2C_DEVICESIZE        128  // 24LC01

// -------------------------------------------
// Select ONE of these for Configuration Memory Size
// --------------------------------------------
// subtract 64 bytes reserved for the protected NVM region above config
// memory (node identity block + headroom — see LCC_NODE_STANDARD.md §7.1)
// Parenthesized deliberately: unparenthesized "I2C_DEVICESIZE-64" expands
// wrong wherever CONFIG_MEM_SIZE is used in a division, e.g.
// "CONFIG_MEM_SIZE / sizeof(buffer)" becomes "I2C_DEVICESIZE-64 / sizeof(buffer)"
// = I2C_DEVICESIZE - (64/sizeof(buffer)), not (I2C_DEVICESIZE-64) / sizeof(buffer).
// Found 2026-06-28: this silently made ConfigMemHelper_reset_config_mem()/
// _clear_config_mem() ('r'/'c' commands) loop ~32767 times instead of 511,
// hammering the same clamped address with rapid-fire writes and producing
// consistent I2C Wire timeouts (error code 5).
#define CONFIG_MEM_SIZE      (I2C_DEVICESIZE-64)
// --------------------------------------------

/////////////////////////////////////////////////////////////////////////////////////
//  Define a valid (and free) I2C address, 0x60 is the default.
// 
// #define I2C_ADDRESS 0x60 
// #define KEYPAD_ADDRESS 0x20
// #define DISPLAY_ADDRESS 0x3C
// #define SERVO_ADDRESS 0x40
// #define EEPROM_ADDRESS 0x50
#define STORAGE_ADDR 0x50  // 0x50 is the default address!
// STOR_WIRE, I2C_SDA, I2C_SCL, TOUCH_*, BRIDGE_SENSOR_PIN, HOME_SENSOR_PIN,
// STEPPER_*, NeoPixel_PinA, MCP2517_*, relay*Pin, ledPin, accPin, BLUE/GOLD_BUTTON_PIN
// are all defined in the board_configs/BoardPins_*.h file selected above.

/*
 *  This is the configuration file for the NeoPixel operation.
 */

// Configureation settings

// #include <cstdint>

/////////////////////////////////////////////////////////////////////////////////////
//  Define the LED blink rates for fast and slow blinking in milliseconds.
// 
//  The LED will alternative on/off for these durations.
#define FREQUENCY 100

// The hardware watchdog (node_watchdog.h): the board resets this long after either core's loop was
// last seen running. 0 turns it off; otherwise 1500-8000 ms. 3 s, as the CommandStation and the Booster
// (the user, 2026-12-08: armed on Turntable too; a reset during a move stops the bridge, and the boot
// re-homes it).
#define NODE_WATCHDOG_TIMEOUT_MS 3000

// Define current version of EEPROM configuration
#define EEPROM_VERSION 8

// The version before this one, when this one only appended settings at the end of CDI.xml and moved
// nothing: a chip at that version keeps its configuration, and only the bytes from EEPROM_APPENDED_ADDR
// on get their defaults (_check_for_nvm_initialization() in the .ino): the appended settings, and what
// config_mem_t keeps after the CDI's part (the event states, Tracks[], References[], Lights[], the
// current track and the bridge's orientation). Tracks[] is worked out again from the CDI at boot, but
// References[] (the reference positions found by calibration) is not: after such an upgrade, find the
// reference positions again, or the corrections compare against zeros.
// Any other version change still writes every default. Set both with the change that appends
// (EEPROM_APPENDED_ADDR: offsetof(config_mem_t, the first appended setting), which is the CDI address
// where it starts); remove both with the next change that moves anything.
// (LCC_RPiPico_Common/node_backport_plan.md Phase 4, from LCC_RPiPico_Booster by way of PixelLights.)
// For example, a setting appended after the lights, with EEPROM_VERSION 8 -> 9:
// #define EEPROM_VERSION_APPENDED_FROM 8
// #define EEPROM_APPENDED_ADDR         2162   // the CDI's part ends at 2162 (CDI.xml: 128 + 2034)

//  Enable debug outputs if required during troubleshooting.
#define NODE_DEBUG true  // uncomment for debug
#define TT_DEBUG true  // uncomment for debug
// #define TT2_DEBUG true  // uncomment for debug

#define NOTICE_PRINT Serial //serial or tft

// NeoPixel defines

#define NeoPixel_PIO pio0
const uint16_t PixelCount = 2; // number of NeoPixels in the string
const uint8_t PixelPin = NeoPixel_PinA;  // pin for the data line, ignored for Esp8266

#define brightnesss 90
#define MAX_LUMINANCE 100
#define DIM_LUMINANCE 35
#define MIN_LUMINANCE 5
#define i_max_pixel MAX_STRINGS * MAX_LIGHTS     // number of pixel drivers in the daisy-chain

#define MAX_STRINGS 1
#define MAX_LIGHTS 20
#define NumOfLights 2
#define Light_A 1
#define Light_B 0

#define MAX_TRACKS 20
#define NUM_TRACKS 14 // Define number of turntable tracks for default / max, not including the non-track zero position for home sensor
#define MAX_DOORS 16
#define NUM_DOORS 10

// need to define number of all events in event table
// #define NUM_EVENT 5

#define NUM_SERVOS 10
#define NUM_POS 2

#define NUM_TABLE_EVENTS  5
#define NUM_TRACK_EVENTS MAX_TRACKS * 4
#define NUM_DOOR_EVENTS 2 + MAX_DOORS // 2 All events and a toggle for each servo
// Light events
#define NUM_LUM_EVENTS  5
// #define NUM_LIGHT_EVENTS MAX_STRINGS * MAX_LIGHTS * 9
#define NUM_EVENT NUM_DOOR_EVENTS + NUM_LUM_EVENTS + NUM_TRACK_EVENTS + NUM_TABLE_EVENTS 

#define IndexOpenAll NUM_TABLE_EVENTS + NUM_TRACK_EVENTS // PEID(OpenAll) OpenLcb.produce(IndexOpenAll);
#define IndexCloseAll IndexOpenAll + 1 // PEID(CloseAll) OpenLcb.produce(IndexCloseAll);
#define IndexDoor1 IndexCloseAll + 1 // PEID(doors[s].eidDoorOpen/eidDoorClose) OpenLcb.produce(IndexDoor1 + i);
#define IndexLightIn  NUM_TABLE_EVENTS + NUM_TRACK_EVENTS + NUM_DOOR_EVENTS + 1   // Light events  PEID(eidInterior) OpenLcb.produce(IndexLightIn);
#define IndexLightEx IndexLightIn + 1 // PEID(eidExterior) OpenLcb.produce(IndexLightEx);

// relay1Pin, relay2Pin, ledPin, accPin — defined in board_configs/BoardPins_*.h

/*
 *  This is the configuration file for LCC Turntable.
 */

// TFT Screen pixel resolution in landscape orientation.
// HRES, VRES, ROTATION, and TOUCH_ROTATION are defined per-board in
// board_configs/BoardPins_*.h so that different display panels are handled
// correctly without editing this file.
#define DEBOUNCE_TOUCH 40
#define DEBOUNCE_BOX 80

// The TFT interface is defined in User_Setup.h inside the TFT_eSPI Arduino library folder.
// Reference settings used for this board (RP2040, 800x480 parallel 8-bit display):
//
// RP2040 pins
// -----------
// //#define TFT_CS   -1   // chip select permanently tied to GND
// #define TFT_DC   28    // Data/Command control
// #define TFT_RST   2    // Reset
// //#define TFT_RD   -1   // read pin permanently tied to 3V3
// #define TFT_WR   22    // Write strobe (PIO-driven)
//
// PIO data bus — pins must be sequentially increasing:
// #define TFT_D0    6
// #define TFT_D1    7
// #define TFT_D2    8
// #define TFT_D3    9
// #define TFT_D4   10
// #define TFT_D5   11
// #define TFT_D6   12
// #define TFT_D7   13
//
// //#define TOUCH_CS -1   // touch chip select not used
//
// Fonts enabled:
// #define LOAD_GLCD    // Font 1 — original Adafruit 8px font  (~1820 bytes)
// #define LOAD_FONT2   // Font 2 — small 16px font              (~3534 bytes)
// #define LOAD_FONT4   // Font 4 — medium 26px font             (~5848 bytes)
// #define LOAD_FONT6   // Font 6 — large 48px font              (~2666 bytes)
// #define LOAD_FONT7   // Font 7 — 7-segment 48px font          (~2438 bytes)
// #define LOAD_FONT8   // Font 8 — large 75px font              (~3256 bytes)
// #define LOAD_GFXFF   // FreeFonts — 48 Adafruit_GFX fonts FF1-FF48
// #define SMOOTH_FONT
//
// Text datum constants (defined by TFT_eSPI, listed here for reference):
// TL_DATUM 0  TC_DATUM 1  TR_DATUM 2
// ML_DATUM 3  MC_DATUM 4  MR_DATUM 5
// BL_DATUM 6  BC_DATUM 7  BR_DATUM 8
// L_BASELINE 9  C_BASELINE 10  R_BASELINE 11
//
// Standard colour constants (RGB565, defined by TFT_eSPI, listed here for reference):
// TFT_BLACK 0x0000  TFT_NAVY 0x000F  TFT_DARKGREEN 0x03E0  TFT_DARKCYAN 0x03EF
// TFT_MAROON 0x7800  TFT_PURPLE 0x780F  TFT_OLIVE 0x7BE0  TFT_LIGHTGREY 0xD69A
// TFT_DARKGREY 0x7BEF  TFT_BLUE 0x001F  TFT_GREEN 0x07E0  TFT_CYAN 0x07FF
// TFT_RED 0xF800  TFT_MAGENTA 0xF81F  TFT_YELLOW 0xFFE0  TFT_WHITE 0xFFFF
// TFT_ORANGE 0xFDA0  TFT_GREENYELLOW 0xB7E0  TFT_PINK 0xFE19  TFT_BROWN 0x9A60
// TFT_GOLD 0xFEA0  TFT_SILVER 0xC618  TFT_SKYBLUE 0x867D  TFT_VIOLET 0x915C
#define RailColor       0x9A60      /* 150,  75,   0  brown */

#define RedLevel 50   // bridge center
#define BlueLevel 10  // bridge shack
#define GreenLevel 0

// #define USE_SENSORS true  // uncomment for LocoNet sensor reporting

#define UNUSED_PIN 127

/* User Interface Parameters */

#define PageBoxes 32         // number of buttons on all pages for boxes in array. 
// setting buttons = 2 * variables, add to pageboxes to get track count variable box 
#define TrackSelBoxes 38         // ending number of buttons for variable update boxes in array. 
// setting buttons = 7 * tracks, add to TrackSelBoxes to get track box starting point
#define TrackBoxes 156         // ending number of buttons for track update boxes in array. 
// setting buttons = 2 * variables, add to TrackBoxes to get servo variable update box 
#define ServoSelBoxes 158         // ending number of buttons for variable update boxes in array. 
// setting buttons = 6 * servos, add to TrackSelBoxes to get track box starting point
#define ServoBox 218         // ending point for servo boxes in array
// setting buttons = 3 * tracks, add to ServoBox to get track box starting point
#define TrackBox 278         // ending point for turntable diagram track boxes in array. 3 boxes per track, add to get possible boxes
#define PossibleBoxes 500    // space for array of click box boundaries (static boxes plus track boxes)

#define TT_DIA (VRES/2.5)+10    // turn table diameter plus 10
#define TT_RAD (VRES/5)     // turn table radius
#define TT_ROTATION 90      // rotation of TT diagram
#define TT_STATION_SIZE 18    // size of track button
#define TT_CX HRES/2        // center X position
#define TT_CY VRES/2        // center Y position
#define TT_B_WIDTH 12     // button width
#define TT_S_WIDTH 8      // track width
#define TT_S_SPACE 65     // space between tracks

#define T_FRINGE  5   // added pixels around a touch box

// Stepper tracks
#define NumberOfReferences 10   // Define max number of stepper reference points

/*           Stepper Section

 Define the stepper controller in use according to those available below, refer to the
 documentation for further details on which to select for your application.

 ULN2003_HALF_CW     : ULN2003 in half step mode, clockwise homing/calibration
 ULN2003_HALF_CCW    : ULN2003 in half step mode, counter clockwise homing/calibration
 ULN2003_FULL_CW     : ULN2003 in full step mode, clockwise homing/calibration
 ULN2003_FULL_CCW    : ULN2003 in full step mode, counter clockwise homing/calibration
 A4988               : Two wire drivers (eg. A4988, DRV8825)
 A4988_INV           : Two wire drivers (eg. A4988, DRV8825), with enable pin inverted

 NOTE: If you are using a different controller than those already defined, refer to
 the documentation to define the appropriate configuration variables. Note there are
 some controllers that are pin-compatible with an existing defined controller, and
 in those instances, no custom configuration would be required.
*/
// #define STEPPER_DRIVER ULN2003_HALF_CW
// #define STEPPER_DRIVER ULN2003_HALF_CCW
// #define STEPPER_DRIVER ULN2003_FULL_CW
// #define STEPPER_DRIVER ULN2003_FULL_CCW
// #define STEPPER_DRIVER A4988
#define STEPPER_DRIVER A4988_INV

/////////////////////////////////////////////////////////////////////////////////////
//  Define the various stepper configuration items below if the defaults don't suit
//
//  Disable the stepper controller when idling, comment out to leave on. Note that this
//  is handy to prevent controllers overheating, so this is a recommended setting.
#define DISABLE_OUTPUTS_IDLE
// 
//  Define the acceleration and speed settings.
#define STEPPER_MAX_SPEED 1800     // Maximum possible speed the stepper will reach
#define STEPPER_ACCELERATION 180   // Acceleration and deceleration rate
// 
#define FULLSTEPS 400
// If using a gearing or microstep setup with larger than 32767 steps, you need to set the
// gearing factor appropriately.
#define STEPPER_GEARING_FACTOR 1    //15 for layout
#define DRIVER_BOARD_STEPPING 16    // 1, 2, 4, 8, or 16 are valid
#define FTS FULLSTEPS * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING
// This section is legacy hardcode track positioning
// for a 1.8 deg stepper, there are 200 full steps
const long FULL_STEPS_PER_REVOLUTION = FULLSTEPS*STEPPER_GEARING_FACTOR;
const long FULL_TURN_STEPS = FTS; // calculated steps

// define the position of each track for program defaults

const long Bump = 10*STEPPER_GEARING_FACTOR;

const long entryTrack1 = (FULL_TURN_STEPS-(FULL_TURN_STEPS / 36 * 2) + (1*STEPPER_GEARING_FACTOR));
const long entryTrack2 = (FULL_TURN_STEPS-(FULL_TURN_STEPS / 36 * 1) + (38*STEPPER_GEARING_FACTOR));
const long entryTrack3 = 33*STEPPER_GEARING_FACTOR;       // home location
const long houseTrack1 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 11)  + (54*STEPPER_GEARING_FACTOR));
const long houseTrack2 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 10)  + (44*STEPPER_GEARING_FACTOR));
const long houseTrack3 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 9)  + (48*STEPPER_GEARING_FACTOR));
const long houseTrack4 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 8)  + (50*STEPPER_GEARING_FACTOR));
const long houseTrack5 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 7)  + (40*STEPPER_GEARING_FACTOR));
const long houseTrack6 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 6)  + (40*STEPPER_GEARING_FACTOR));
const long houseTrack7 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 5)  + (40*STEPPER_GEARING_FACTOR));
const long houseTrack8 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 4) + (34*STEPPER_GEARING_FACTOR));
const long houseTrack9 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 3)  + (26*STEPPER_GEARING_FACTOR));
const long houseTrack10 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 2)  + (33*STEPPER_GEARING_FACTOR));
const long houseTrack11 = (FULL_TURN_STEPS/2-(FULL_TURN_STEPS / 36 * 0) + (33*STEPPER_GEARING_FACTOR));

//  Define the maximum number of steps homing and calibration will perform before marking
//  these activities as failed. This step count must exceed a single full rotation in order to be useful.
#define SANITY_STEPS FULLSTEPS * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING * 3
// 
//  Define the minimum number of steps the turntable needs to move before the homing sensor
//  deactivates, which is required during the calibration sequence. For high step count
//  setups, this may need to be increased.
#define HOME_SENSITIVITY 20 * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING
#define BRIDGE_SENSITIVITY 10 * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING
#define REHOME_THRESHOLD 1 * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING
#define BRIDGE_PRECISION 10 * STEPPER_GEARING_FACTOR * DRIVER_BOARD_STEPPING
// 
//  Override the step count determined by automatic calibration by uncommenting the line
//  below, and manually defining a specific step count.
// #define FULL_STEP_COUNT 6400
// 
// Ensure AUTO and MANUAL phase switching has a value to test.
#define AUTO 1
#define MANUAL 0

/////////////////////////////////////////////////////////////////////////////////////
//  Define the active state for the homing sensor.
//  LOW = When activated, the input is pulled down (ground or 0V).
//  HIGH = When activated, the input is pulled up (typically 5V). 
#define HOME_SENSOR_ACTIVE_STATE LOW

/////////////////////////////////////////////////////////////////////////////////////
//  REQUIRED FOR BRIDGE MODE ONLY - Define the active state for the bridge position sensor.
//  LOW = When activated, the input is pulled down (ground or 0V).
//  HIGH = When activated, the input is pulled up (typically 5V).
#define BRIDGE_SENSOR_ACTIVE_STATE LOW

/////////////////////////////////////////////////////////////////////////////////////
//  Define the active state for the phase switching relays.
//  LOW = When activated, the input is pulled down (ground or 0V).
//  HIGH = When activated, the input is pulled up (typically 5V).
// #define RELAY_ACTIVE_STATE HIGH

/////////////////////////////////////////////////////////////////////////////////////
//  Define phase switching behaviour.
//  PHASE_SWITCHING options:
//  AUTO    : When defined, phase will invert at PHASE_SWITCH_START_ANGLE, and revert
//            at PHASE_SWITCH_STOP_ANGLE (see below).
//  MANUAL  : When defined, phase will only invert using the Turn_PInvert command.
//  Refer to the documentation for the full explanation on phase switching, and when
//  it is recommended to change these options.
#define PHASE_SWITCHING AUTO

/////////////////////////////////////////////////////////////////////////////////////
//  Define automatic phase switching angle.
//  If PHASE_SWITCHING is set to AUTO (see above), then when the turntable rotates
//  PHASE_SWITCH_ANGLE degrees from home, the phase will automatically invert.
//  Once the turntable reaches a further 180 degrees, the phase will automatically revert.
//  Refer to the documentation for the full explanation on phase switching, and how to
//  define the angle that's relevant for your layout.
// #define PHASE_SWITCH_ANGLE 45

/////////////////////////////////////////////////////////////////////////////////////
//  Define the LED blink rates for fast and slow blinking in milliseconds.
//  The LED will alternative on/off for these durations.
#define LED_FAST 100
#define LED_SLOW 500

/////////////////////////////////////////////////////////////////////////////////////
//  ADVANCED OPTIONS
//  In normal circumstances, the settings below should not need to be adjusted unless
//  requested by support ticket, or if Tinkerers or Engineers are working with alternative
//  stepper drivers and motors.
// 
//  Override the default debounce delay (in ms) if using mechanical home/limit switches that have
//  "noisy" switch bounce issues.
//  In TRAVERSER mode, default is 10ms as these would typically use mechanical switches.
//  In TURNTABLE mode, default is 0ms as these would typically use hall effect sensors.
#define DEBOUNCE_DELAY 0

#endif

