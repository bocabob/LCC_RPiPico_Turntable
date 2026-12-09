/*
 * Parts of this © 2022 Peter Cole, 2023-5 Bob Gamble
 *
 *  This file is a part of the LCC Turntable project
 *
 *  This is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  It is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  For a copy of the GNU General Public License see <https://www.gnu.org/licenses/>.
*/

#include "UserInterface.h"
#include "BoardSettings.h"
#include "TTvariables.h"
// RA8876Registers.h (pulled in above via UserInterface.h → DisplayDriver.h)
// defines RED/GREEN/BLUE as RGB565 color values.  NeoPixelConnect.h redefines
// them as channel indices (0, 1, 2).  Undef first to suppress the warning.
// Display code uses TFT_RED / TFT_GREEN / TFT_BLUE, not these bare names,
// so the RA8876 definitions are not needed in this translation unit.
#undef RED
#undef GREEN
#undef BLUE
#include <NeoPixelConnect.h>

#include "DisplayDriver.h"   // selects TFT_eSPI or RA8876_RP2040 wrapper
#include "src/application_drivers/my_bb_captouch.h"
#include <cstring>
#include "mdebugging.h"
#include "src/drivers/canbus/can_types.h"
#include "config_mem_helper.h"
#include "src/openlcb/openlcb_application_dcc_detector.h"
#include "callbacks.h"
#if !defined(DISPLAY_DRIVER_RA8876_NATIVE)
#include "NotoSansBold36Font.h"   // compiled-in smooth font for the fast clock — see drawFastClock()
#endif

extern openlcb_node_t *OpenLcbUserConfig_node_id;

extern config_mem_t ConfigMemHelper_config_data;

extern railcom_info_t _RailCom[MAX_TRACKS];
extern volatile bool _railcom_dirty;

// extern AccelStepper stepper;

/*
typedef struct _fttouchinfo
{
  int count;
  uint16_t x[5], y[5];
  uint8_t pressure[5], area[5];
} TOUCHINFO;
*/
TOUCHINFO ti;
TOUCHINFO  _current_state = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
TOUCHINFO  _last_state = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};

const char *szNames[] = {"Unknown", "FT6x36", "GT911", "CST820", "CST226", "MXT144", "AXS15231"};

BBCapTouch tp;

// #include "TAMC_GT911.h"
/*
typedef struct
{
  uint8_t id;
  uint16_t x;
  uint16_t y;
  uint8_t size;
} TP_Point;
*/

// TP_Point  _current_state = TP_Point(0,0,0,0);
// TP_Point  _last_state = TP_Point(0,0,0,0);
bool _changed = false;
uint32_t read_started_ms = millis();
uint32_t _last_change = millis();
uint32_t _db_time = DEBOUNCE_TOUCH;	// Debounce time (ms).

// Create an instance of NeoPixelConnect and initialize it
// to use GPIO pin PixelPin as the control pin, for a string
// of PixelCount neopixels. Name the instance strip

NeoPixelConnect strip(PixelPin, PixelCount, NeoPixel_PIO, 0);

bool pixelsOn = false;
bool _displayOK = false;   // set true only if tft.init() succeeds
int activeScreen = 0;
// True while a full page redraw is executing on Core 1 (setup1 → drawHomePage etc.).
// Core 0's updateBridgeAnimation() and updateDisplay() must not touch the GE
// concurrently.  activeScreen is set at the START of each page function so that
// setHotSpot() tags hotboxes with the correct screen number; this flag is the
// actual gate that keeps Core 0 out until all GE ops are complete.
volatile bool _display_page_drawing = false;
int editTrack = 0;
int editServo = 0;

unsigned long gearingFactor = STEPPER_GEARING_FACTOR;
// const byte numChars = 20;
// char serialInputChars[numChars];
// bool newSerialData = false;
// bool testCommandSent = false;
// uint8_t testActivity = 0;
// uint8_t testStepsMSB = 0;
// uint8_t testStepsLSB = 0;

HotBox HotBoxes[PossibleBoxes];

// Display object — type is TFT_eSPI or TT_Display depending on DISPLAY_DRIVER_*
DISPLAY_DECLARE_TFT;

// ---------------------------------------------------------------------------
//  Display dirty flags — see UserInterface.h for full description
// ---------------------------------------------------------------------------
volatile uint8_t  _display_dirty_flags = DISP_DIRTY_NONE;
volatile uint32_t _track_dirty_mask    = 0;
volatile uint32_t _door_dirty_mask     = 0;

void markTrackDirty(int track) {
    if (track < 1 || track >= MAX_TRACKS) return;
    _track_dirty_mask    |= (1UL << track);
    _display_dirty_flags |= DISP_DIRTY_TRACKS;
}
void markDoorDirty(int track) {
    if (track < 1 || track >= MAX_TRACKS) return;
    _door_dirty_mask     |= (1UL << track);
    _display_dirty_flags |= DISP_DIRTY_DOORS;
}
void markBridgeDirty() {
    _display_dirty_flags |= DISP_DIRTY_BRIDGE;
}

extern bool isStepperRunning();
extern long getCurrentPosition();
extern void runStepper();

/* Create an instance of the touch screen library */
// TAMC_GT911 tp = TAMC_GT911(TOUCH_SDA, TOUCH_SCL, TOUCH_INT, TOUCH_RST, HRES, VRES);
// TFT_Touch touch = TFT_Touch(DCS, DCLK, DIN, DOUT);

// ===== Process Consumer-eventIDs =====
void TurntableCallback(uint16_t callin) {
  // A firmware upgrade holds the turntable (NodeFirmware_hold(), callbacks.cpp): no new move and no other
  // command until it ends. A track's occupancy still reaches the display.
  if (Callbacks_firmware_hold()) {
    bool occupancy = callin >= NUM_TABLE_EVENTS
                     && callin < NUM_TABLE_EVENTS + ConfigMemHelper_config_data.attributes.TrackCount * 3
                     && (callin - NUM_TABLE_EVENTS) % 3 == 2;
    if (!occupancy) {
      Serial.print("Firmware upgrade under way: consumer event ");
      Serial.print(callin);
      Serial.println(" not acted on");
      return;
    }
  }
  dP("\nEventid callback: index="); dP((uint16_t)callin); 
  uint16_t index;
  uint8_t current;
  uint8_t target;
  index = callin;
// Invoked when an event is consumed; 
// drive actions as needed from index of all events.
//
//dPS((const char*)"\npceCallback: Event Index: ", index);
// dP("\neventid callback: index="); dP((uint16_t)index);
  if (index < NUM_TABLE_EVENTS){    
        switch (index) { //
          case 0:  // CEID(Rehome)
          touchCommand(4);
          break;
          case 1:  //  CEID(IncrementTrack) 
          touchCommand(9);
          break;
          case 2:  //  CEID(DecrementTrack) 
          touchCommand(5);
          break;
          case 3:  //  CEID(RotateTrack180) 
          touchCommand(1);
          break;
          case 4:  //  CEID(ToggleBridgeLights) 
          touchCommand(2);
          break;
          default:
            // do nothing
          break;
        }
  }
 else if (index < NUM_TABLE_EVENTS + ConfigMemHelper_config_data.attributes.TrackCount * 3) {
    index = index - NUM_TABLE_EVENTS;
    // Consumer events are registered for usable tracks 1 through TrackCount (track 0
    // is the homing position and has no command events).  The registration loop uses
    // a zero-based slot offset (slot = track - 1), so slot 0 → track 1, slot N-1 →
    // track N.  Add 1 here to recover the correct 1-based track number.
    uint8_t track = index / 3 + 1;
    uint8_t outputState = index % 3;  // 0=front, 1=back, 2=occupancy, 3=railcom
    switch (outputState) {
      case 0:
      // move back side to track
        MoveToTrack(track,0);
        break;
      case 1:
      // move to track backward
        MoveToTrack(track,32);
        break;
      case 2:
        // Occupancy consumer_status was updated by the LCB stack before this
        // callback fired.  Mark dirty so updateDisplay() redraws the rail
        // colour (UNKNOWN=brown, SET=red/occupied, CLEAR=green/unoccupied).
        markTrackDirty(track);
        break;
    }
      // Door-present tracks: the track-line door indicator and the door button
      // on the button page both need to reflect any state change.
      if (ConfigMemHelper_config_data.Tracks[track].doorPresent) {
        markTrackDirty(track);   // door indicator on the radial track line (screen 1)
        markDoorDirty(track);    // door button on the button page (screen 2)
      }
  }
  else {
    // Adjust index relative to the first non-track consumer event
    index = index - (NUM_TABLE_EVENTS + ConfigMemHelper_config_data.attributes.TrackCount * 3);

    // The next 3 consumer events are luminosity / bridge controls (consumed locally)
    if (index < 3) {
        switch (index) {
          case 0:  // CEID(eidBridge) – toggle bridge lights
            touchCommand(2);
            markBridgeDirty();  // rail colour in bridge interior reflects new consumer_status
            break;
          case 1:  // CEID(eidHighLuminosity_On)
            DimmerHigh();
            break;
          case 2:  // CEID(eidLowLuminosity_On)
            DimmerLow();
            break;
          default:
            break;
        }
    }
    // PAIRED-EVENT EXPERIMENT: door-confirmed events are no longer handled here —
    // see TurntableDoorConfirmed() below. Both callbacks.cpp callers intercept the
    // door index range before ever calling TurntableCallback(), since interpreting
    // them correctly needs different logic per path (see that function's comment).
  }
}

// PAIRED-EVENT EXPERIMENT v2: called directly from callbacks.cpp (not routed
// through TurntableCallback()) for both the Identified path and the live-PCER
// path, since the two need different interpretation:
//   - Identified path: `status` is the real SET/CLEAR/UNKNOWN carried by the
//     Producer Identified message (used for LCC-login state recovery).
//   - Live PCER path: callbacks.cpp always passes EVENT_STATUS_SET here, because
//     the mere fact that a PC Event Report for this specific event (eidDoorOpen
//     or eidDoorClose) arrived at all IS the state signal — unlike the old
//     single ambiguous ToggleDoor event, there's no separate polarity bit to
//     read (a bare PC Event Report never carries one at the protocol level),
//     and none is needed: Roundhouse only ever sends the one event that's
//     currently true (each event now does double duty as both the command
//     Turntable sends and the confirmation Roundhouse echoes back).
//
// isOpenEvent: true if this is the door's eidDoorOpen slot, false if it's
// eidDoorClose.
void TurntableDoorConfirmed(int doorIdx, bool isOpenEvent, event_status_enum status) {
  if (doorIdx < 0 || doorIdx >= ConfigMemHelper_config_data.attributes.DoorCount) return;

  // Note: _config_dirty is NOT set here.  The Turntable does not independently
  // persist door display state to its own NVM.  The Roundhouse is the single
  // authoritative source for door state.
  if (status == EVENT_STATUS_SET) {
    ConfigMemHelper_config_data.producer_status[2 + doorIdx] = isOpenEvent ? EVENT_STATUS_SET : EVENT_STATUS_CLEAR;
  } else if (status == EVENT_STATUS_UNKNOWN) {
    ConfigMemHelper_config_data.producer_status[2 + doorIdx] = EVENT_STATUS_UNKNOWN;
  }
  // A CLEAR on one event of the pair is not acted on — the corresponding SET on
  // its opposite (already handled independently, whether now or on a later
  // message) is what carries the meaningful signal.

  // Mark every track whose door indicator belongs to this servo dirty.
  // updateDisplay() will pick the right draw call for the active screen.
  for (int t = 1; t <= ConfigMemHelper_config_data.attributes.TrackCount; t++) {
    if (ConfigMemHelper_config_data.Tracks[t].doorPresent && ConfigMemHelper_config_data.Tracks[t].servoNumber == doorIdx) {
      markTrackDirty(t);   // door indicator on the radial track line (screen 1)
      markDoorDirty(t);    // door button on the button page (screen 2)
    }
  }
}


void setupDisplay()
{
#if defined(DISPLAY_DRIVER_RA8876_TFTESPI)
  // SPI1 pin mapping must be configured before TFT_eSPI_RA8876 calls begin().
  // The TFT_eSPI library reads USER_SETUP pin defines at compile time, but
  // the RP2040 hardware SPI mux must also be set at runtime on Philhower core.
  // DISPLAY_SDI = GPIO8  = SPI1 RX (MISO from RP2040 perspective)
  // DISPLAY_SDO = GPIO11 = SPI1 TX (MOSI from RP2040 perspective)
  // Philhower panics if setTX/setRX is called with a pin whose hardware
  // function doesn't match — so these must not be swapped.
  SPI1.setRX(DISPLAY_SDI);   // GPIO8,  SPI1 RX
  SPI1.setTX(DISPLAY_SDO);   // GPIO11, SPI1 TX
  SPI1.setSCK(DISPLAY_SCK);  // GPIO10, SPI1 SCK
  // Note: do NOT call SPI1.setCS() here — TFT_eSPI manages CS as a GPIO;
  // assigning it as a hardware-CS pin can prevent TFT_eSPI from driving it.
  SPI1.begin();
#endif

#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // Native wrapper: init() returns bool — fail fast if chip doesn't respond.
  _displayOK = tft.init();
  if (!_displayOK) {
    Serial.println(F("ERROR: tft.init() failed — display not responding. "
                     "Check wiring and power. Display features disabled."));
    Serial.flush();
    // Touch controller is on the same board; skip it too.
    return;
  }
#else
  // TFT_eSPI modes: init() is void — hangs if chip absent, succeeds otherwise.
  tft.init();
  _displayOK = true;
#endif

  tft.setRotation(ROTATION);
  tft.fillScreen(TFT_BLACK);

  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);

  // calibration values from prior run of the display calibration library example
// touch.setCal(3668, 365, 3422, 258, 480, 320, 1);
// touch.setCal(3671, 356, 3459, 297, 480, 320, 1);

  tp.init(TOUCH_SDA, TOUCH_SCL, TOUCH_RST, TOUCH_INT, 400000, &TOUCH_WIRE);
  int iType = tp.sensorType();
  Serial.printf("Sensor type = %s\n", szNames[iType]);

#if defined(TOUCH_RST) && defined(DISPLAY_RST) && (TOUCH_RST == DISPLAY_RST)
  // TOUCH_RST and DISPLAY_RST share the same physical pin on this breakout
  // (see NodeConfig.h). tp.init()'s chip-type auto-detection (BBCapTouch::reset())
  // toggles that pin with real 100ms-low/250ms-high reset pulses while probing
  // for GT911/CHSC6540/AXS15231 — which also resets the RA8876/LT7381 display
  // controller back to power-on defaults, undoing everything tft.init() just
  // configured. Without this re-init, every subsequent draw call succeeds (no
  // error, no hang) but is invisible, because the display chip's own
  // timing/enable registers were silently reset back to power-on defaults.
  tft.init();
  tft.setRotation(ROTATION);
#endif

  Serial.println("bb_captouch Touch: Ready");
  // tp.begin();

  tp.setOrientation(TOUCH_ROTATION, HRES, VRES);

  // pinMode(TFT_BL, OUTPUT);    // lcd light
  // digitalWrite(TFT_BL, LOW);
  // digitalWrite(TFT_BL, HIGH);

  Serial.println(F("Setup Display"));
  Serial.flush();
  tft.setCursor(0, 0, 4);
  tft.println(F("LCC Turntable Control"));
  tft.setCursor(50, 50, 2);
  tft.println("");
  tft.print(F("Version "));
  tft.println(VERSION);
  tft.print(F("by Bob Gamble"));


  activeScreen = 0;

  for (int i = 0; i < (sizeof(HotBoxes) / sizeof(HotBox)); i++) {
    HotBoxes[i].screen = 0;
    HotBoxes[i].X1 = 0;
    HotBoxes[i].X2 = 0;
    HotBoxes[i].Y1 = 0;
    HotBoxes[i].Y2 = 0;
  }

  Serial.println(F("<<< Display READY >>>"));
// write_to_display();
}

void displayConfig() {  // Function to display the defined stepper motor config.
  // Basic setup, display what this is.
  // Serial.begin(115200);
  // while(!Serial);
  Serial.print(F("LCC Turntable version "));
  Serial.println(VERSION);
  if (fullTurnSteps == 0) {
    Serial.println(F("LCC-Turntable has not been calibrated yet"));
  } else {
#ifdef FULL_STEP_COUNT    
    Serial.print(F("Manual override has been set for "));
#else
    Serial.print(F("LCC-Turntable has been calibrated for "));
#endif
    Serial.print(fullTurnSteps);
    Serial.println(F(" steps per revolution"));
  }
  Serial.print(F("Gearing factor set to "));
  Serial.println(gearingFactor);
  
  if (calibrating) {
    Serial.println(F("Calibrating..."));
  } else {
    if (homed == 0 ){
      Serial.println(F("Homing..."));
    }
  }

}

void notice(const char *string)
{
  NOTICE_PRINT.println(string);
}

void drawButton(int box, int length, int32_t x, int32_t y, uint32_t fg_color,const char *string)
{
// Draw a rounded rectangle that has a line thickness of r-ir+1 and bounding box defined by x,y and w,h
// The outer corner radius is r, inner corner radius is ir
// The inside and outside of the border are anti-aliased
// drawSmoothRoundRect(int32_t x, int32_t y, int32_t r, int32_t ir, int32_t w, int32_t h, uint32_t fg_color, uint32_t bg_color = 0x00FFFFFF, uint8_t quadrants = 0xF);
tft.setTextDatum(TC_DATUM);  // Set text plotting reference datum to Top Centre (TC)
tft.setTextPadding(tft.textWidth(string, 2)); // get the width of the text in pixels
tft.drawSmoothRoundRect( x,  y,  10,  9,  length,  24,  fg_color, TFT_BLACK, 0xF);
setHotSpot(box, x, y, x + length, y + 23);
tft.drawString(string, x+(length/2), y+4, 2);
tft.setTextPadding(0); // set to zero
}

// Last-known fast clock value, cached so the home page can redraw it after
// anything else wipes that screen region (page entry fillScreen(), or the
// turntable bridge's fillCircle() erase — both land on top of the clock's
// draw area at (5, VRES/2-30) since drawFastClock() itself is only invoked
// reactively from Callbacks_on_broadcast_time_time_changed() and has no
// periodic redraw of its own). See LCC_NODE_STANDARD.md-style dirty-region
// gotchas: this is the same "reactive draw stomped by an unrelated redraw"
// pattern as the CurrentTrack/drawBridge() bug documented there.
static int  _lastFastClockHour   = -1;
static int  _lastFastClockMinute = -1;
static bool _lastFastClockValid  = false;

// Re-issue the last known fast clock value. No-op if none has arrived yet.
// Call this after any home-page redraw that may have erased the clock's
// screen region (page draw, bridge animation, dirty-flag bridge service).
//
// force=true always redraws immediately (used right after a page draw,
// which is a rare, one-shot event). force=false (the default) throttles to
// at most once per _CLOCK_REDRAW_MIN_MS — needed because the smooth-font
// path's loadFont()/unloadFont() parse the font's glyph metrics table from
// flash on every call, and the bridge-motion callers
// (updateBridgeAnimation()/updateDisplay()) can otherwise fire many times
// per second while the turntable is actively rotating.
void redrawFastClockIfKnown(bool force = false)
{
  if (!_lastFastClockValid) return;

  static const uint32_t _CLOCK_REDRAW_MIN_MS = 500;
  static uint32_t _lastRedrawMs = 0;
  uint32_t nowMs = millis();

  if (!force && (nowMs - _lastRedrawMs) < _CLOCK_REDRAW_MIN_MS) return;

  _lastRedrawMs = nowMs;
  drawFastClock(_lastFastClockHour, _lastFastClockMinute);
}

void drawFastClock(int hour, int minute)
{
  _lastFastClockHour   = hour;
  _lastFastClockMinute = minute;
  _lastFastClockValid  = true;

  tft.setTextDatum(ML_DATUM);  // Set text plotting reference datum to Top Centre (TC)
  // tft.setTextPadding(100); // get the width of the text in pixels
  // tft.drawString("Clock", HRES/2, VRES/2, 4);
  // tft.setTextPadding(0); // set to zero

      //   broadcast_clock_state_t* clock = OpenLcbApplicationBroadcastTime_get_clock(BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK);
      //   // clock->is_running = true;
      //   printf("Current time: %02d:%02d\n", clock->time.hour, clock->time.minute);
  switch (activeScreen)
  {
  case  1:
  {
    String TimeText;
    TimeText+= "Fast Clock: ";
    TimeText+= hour;
    TimeText+= ":";
    if (minute < 10) {
      TimeText+= "0"; // Add leading zero for minutes less than 10
    }
    TimeText+= minute;
    char buffer[30];
    TimeText.toCharArray(buffer,30);
    // Font "5" is a real, intentionally-added font (16×32 RA8876 CGROM,
    // between Font 4's 26px and Font 6-8's 48-75px) — but it only exists in
    // DisplayDriver.cpp's TT_Display::_selectFont(), which is compiled in
    // only for DISPLAY_DRIVER_RA8876_NATIVE. This combo (and the Parallel
    // combo, which uses vanilla TFT_eSPI) instead get TFT_eSPI_RA8876's own
    // font table, where slot 5 is an unused stub (null glyph data, height 0)
    // — that's why this text silently rendered nothing here.
    //
    // Neither TFT_eSPI nor TFT_eSPI_RA8876 ship a ~32px full-alphanumeric
    // bitmap font, and 2x-scaling a smaller bitmap font (e.g. Font 2) looks
    // pixelated (nearest-neighbour). Instead use a real anti-aliased 32px
    // smooth font, compiled straight into flash as a PROGMEM byte array
    // (NotoSansBold36Font.h — same "asset embedded as a C array" pattern
    // used elsewhere in this codebase, e.g. the CDI byte array) — no
    // filesystem or upload step needed. Loaded/drawn/unloaded narrowly
    // around just this draw call so bitmap fonts used everywhere else
    // (buttons, tracks, etc.) are unaffected.
#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
    {
      int ty = (VRES/2)-30;
      int fh = tft.fontHeight(5);
      tft.fillRect(5, ty - fh/2, tft.textWidth("Fast Clock: 00:00", 5) + 10, fh, TFT_BLACK);
      tft.drawString(buffer, 5, (VRES/2)-30, 5);
    }
#else
    {
      tft.loadFont(NotoSansBold36);
      int ty = (VRES/2)-30;
      int fh = tft.fontHeight();
      // Erase against the placeholder's width, not buffer's — hour isn't
      // zero-padded, so the string is narrower for single-digit hours than
      // for double-digit ones; erasing only to the current frame's width
      // would leave stale pixels from a wider previous frame.
      tft.fillRect(5, ty - fh/2, tft.textWidth("Fast Clock: 00:00") + 20, fh, TFT_BLACK);
      tft.drawString(buffer, 5, (VRES/2)-30);
      tft.unloadFont();
    }
#endif

    // tft.setCursor(HRES/8, (VRES/2)-30);
    // tft.print(hour);
    // tft.print(":");
    // if (minute < 10) {
    //   tft.print("0"); // Add leading zero for minutes less than 10
    // }
    // tft.print(minute);
    break;
  }
  case 2:
    tft.setCursor(HRES/2, (VRES-30));
    tft.print(hour);
    tft.print(":");
    if (minute < 10) {
      tft.print("0"); // Add leading zero for minutes less than 10
    }
    tft.print(minute);
    break;
  default:
    break;
  }
}

void drawHomePage()
{
  // Set activeScreen first so setHotSpot() tags every hotbox with screen == 1.
  // _display_page_drawing is set to true at the same time to keep Core 0's
  // updateBridgeAnimation() / updateDisplay() from touching the GE concurrently
  // (two-core SPI race on SPI1 → "2D ready failed").  Cleared once all drawing
  // is complete.
  activeScreen = 1;
  _display_page_drawing = true;
  /*
  main page from which to operate
  shows turntable with tracks and doors
  operational buttons for main TT functions and lights
  links to configuration settings and diagnostic reports
  */
  int butLen = HRES / 8 - 10;
  int Lcol = 5;
  int Rcol = HRES - butLen - 5;
  int vSpace = 40;
  int row = 5;
  // Clear the screen
  tft.fillScreen(TFT_BLACK);
  drawButton(13,butLen,Lcol,row,TFT_GREEN,"Diagnostics"); // go to diagnostics page
  // drawButton(12,butLen,Lcol,row,TFT_GREEN,"Settings");  // go to settings page
  row = row + vSpace;
  drawButton(18,butLen,Lcol,row,TFT_GREEN,"Button Page"); // go to button page
  // drawButton(18,butLen,Lcol,row,TFT_GREEN,"Configuration"); // go to config page
  row = row + vSpace;
  // drawButton(3,90,Lcol,row,TFT_GREEN,"Configure");  // run configuration routine
  row = row + vSpace;
  drawButton(4,butLen,Lcol,row,TFT_GREEN,"Re-Home");  // run find home routine
  row = row + vSpace*5;
  drawButton(5,butLen,Lcol,row,TFT_GREEN,"Decrement");  // move one track back
  drawButton(9,butLen,Rcol,row,TFT_GREEN,"Increment");  // move to next track
  row = 5;
  drawButton(7,butLen,Rcol,row,TFT_GREEN,"RH Interior");  // toggle RH interior light
  row = row + vSpace;
  drawButton(8,butLen,Rcol,row,TFT_GREEN,"RH Exterior");  // toggle RH exterior light
  row = row + (vSpace * 2);
  drawButton(10,butLen,Rcol,row,TFT_GREEN,"Open All");  // open all doors
  row = row + vSpace;
  drawButton(11,butLen,Rcol,row,TFT_GREEN,"Close All"); // close all doors
  row = VRES - vSpace;
  drawButton(6,250,((HRES/2)-375),row,TFT_GREEN,"Clockwise Bump Bar");  // execute bump bar routine
  drawButton(6,250,((HRES/2)+125),row,TFT_GREEN,"Counterclockwise Bump Bar");  // execute bump bar routine
  setHotSpot(6, 1, row, HRES - 2, row + 23);

  drawTurnTable();

#if !defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // TFT_eSPI modes: drawBridge() (called from drawTurnTable) erases the TT
  // interior with fillCircle().  Restore track lines here, still inside the
  // _display_page_drawing guard, so Core 0's updateBridgeAnimation() cannot
  // race with this Core 1 SPI1 access.  Without this guard the post-
  // drawHomePage() drawTracks() call in setup1() runs after _display_page_drawing
  // is cleared, allowing Core 0 to call drawBridge() simultaneously → SPI
  // corruption → cycling partial draws + blank freeze.
  if (fullTurnSteps != 0) drawTracks();
#endif

  // fillScreen() above wiped any previously-drawn fast clock text; redraw it
  // now that the home page's static layout is back in place. force=true —
  // this only runs on page entry, not on every animation tick.
  redrawFastClockIfKnown(true);

  // All drawing complete — release Core 0.
  _display_page_drawing = false;
}



void drawButtonPage()
{
  activeScreen = 2;
  int butLen = HRES / 8 - 10;
  int col = 5;
  int hSpace = (HRES / 6);
  int vSpace = 40;
  int row = VRES - (vSpace * 3);
  // Clear the screen
  tft.fillScreen(TFT_BLACK);
  drawButton(14,butLen,col,row,TFT_GREEN,"TurnTable");  // go to home page
  // col = col + hSpace;
  // drawButton(12,butLen,col,row,TFT_GREEN,"Settings");  // go to settings page
  // col = col + hSpace;
  // drawButton(18,butLen,col,row,TFT_GREEN,"Configuration"); // go to config page
  col = col + hSpace;  
  drawButton(4,butLen,col,row,TFT_GREEN,"Re-Home");  // run find home routine
  col = col + 2*hSpace;  
  drawButton(9,butLen,col,row,TFT_GREEN,"Increment");  // move to next track
  col = col + hSpace;  
  drawButton(10,butLen,col,row,TFT_GREEN,"Open All");  // open all doors
  col = col + hSpace;  
  drawButton(8,butLen,col,row,TFT_GREEN,"RH Exterior");  // toggle RH exterior light

  row = VRES - (vSpace * 2);
  col = 5;
  drawButton(13,butLen,col,row,TFT_GREEN,"Diagnostics"); // go to diagnostics page
  col = col + hSpace;    
  // drawButton(3,90,col,row,TFT_GREEN,"Configure");  // run configuration routine
  col = col + 2*hSpace;  
  drawButton(5,butLen,col,row,TFT_GREEN,"Decrement");  // move one track back
  col = col + hSpace;  
  drawButton(11,butLen,col,row,TFT_GREEN,"Close All"); // close all doors
  col = col + hSpace; 
  drawButton(7,butLen,col,row,TFT_GREEN,"RH Interior");  // toggle RH interior light
  row = VRES - vSpace; 
  drawButton(6,250,((HRES/2)-375),row,TFT_GREEN,"Clockwise Bump Bar");  // execute bump bar routine
  drawButton(6,250,((HRES/2)+125),row,TFT_GREEN,"Counterclockwise Bump Bar");  // execute bump bar routine
  setHotSpot(6, 1, row, HRES - 2, row + 23);

  butLen = 60;
  // col = 10;
  row = 10;
  int box = TrackBox;
  // char buttonText[12] = "";
  // tft.setTextColor(TFT_BLUE);
  tft.setTextDatum(MC_DATUM);  // Set text plotting reference datum to Middle Center 
  tft.setTextPadding(tft.textWidth("99", 2)); // get the width of the text in pixels
  // tft.drawString(" ", 0, 0, 2); 
  // tft.setTextColor(TFT_WHITE);
  for (int track = 1; track <= ConfigMemHelper_config_data.attributes.TrackCount; track++) {
    box = (TrackBox +(track*3));
    row = 1 + ((track-1) % 9) * 40;
    col = 5 + (HRES / 2) * (int)((track-1) / 9);
    tft.drawString(ConfigMemHelper_config_data.attributes.tracks[track].trackName, col+60, row+6, 2);  // draw the name of the track
    // tft.drawString(TrackTag[track], col+15, row, 2);  // draw the tag of the track
    col = col + 140;
    // buttonText[12] = '\0'; // null terminate the string
    // strcat(buttonText, TrackTag[track]); 
    // strcat(buttonText,"Front");
    drawButton(box,butLen,col,row,TFT_BLUE,"Front");  // track button
    // buttonText[12] = '\0'; // null terminate the string
    // strcat(buttonText, TrackTag[track]); 
    // strcat(buttonText,"Back");
    drawButton(box+1,butLen,col+butLen+10,row,TFT_YELLOW,"Back");  // track button
    if (ConfigMemHelper_config_data.Tracks[track].doorPresent) {
      drawDoorButton(track);  // door button
    }    
  }
}

void drawDoorButton(int track)
{ 
  int butLen = 60;
  int box = (TrackBox +(track*3));
  int row = 1 + ((track-1) % 9) * 40;
  int col = 145 + (HRES / 2) * (int)((track-1) / 9)+butLen+butLen+20;
  
  switch (ConfigMemHelper_config_data.producer_status[2+ConfigMemHelper_config_data.Tracks[track].servoNumber]) {

    case EVENT_STATUS_UNKNOWN:
      drawButton(box+2,butLen,col,row,TFT_YELLOW,"Door");  // door button 
      break;

    case EVENT_STATUS_SET:
      drawButton(box+2,butLen,col,row,TFT_RED,"Door");  // door button
      break;

    case EVENT_STATUS_CLEAR:
      drawButton(box+2,butLen,col,row,TFT_GREEN,"Door");  // door button
      break;
  }
    
}

void drawDiagnosticPage()
{
  activeScreen = 4;
  _display_page_drawing = true;
  int butLen = HRES / 8 - 10;
  int hSpace = (HRES / 6);
  int col = 10;
  int vSpace = 40;
  int row = VRES - (vSpace * 1);
  // Clear the screen
  tft.fillScreen(TFT_BLACK);
  drawButton(15,butLen,col,row,TFT_RED,"Zero NVM");  // reset all settings to defaults and restart
  col = col + hSpace;
  drawButton(12,butLen,col,row,TFT_RED,"Set Defaults");  // reset all settings to defaults and restart
  col = col + hSpace;
  drawButton(3,butLen,col,row,TFT_RED,"References");  // run find reference routine
  col = col + hSpace;
  drawButton(20,butLen,col,row,TFT_YELLOW,"Restart");  // reset all settings to defaults and restart
  col = col + hSpace;
  drawButton(14,butLen,col,row,TFT_GREEN,"TurnTable");  // go to turntable graphical page
  col = col + hSpace;
  drawButton(18,butLen,col,row,TFT_GREEN,"Buttons"); // go to turntable button page

  drawDiagnostics();
  listServos(0);
  listReverences(0);
  tft.setCursor((HRES/2)+50, 0, 2);
  drawTrackMatrix((HRES/2)+50);
  _display_page_drawing = false;
}


void drawDiagnostics()
{
  tft.setTextPadding(0); // reset to zero
  tft.setTextDatum(TL_DATUM); // Top Left is datum
   
  tft.setCursor(0, 0, 2);
  tft.print(F("LCC Turntable Control version ")); 
  tft.println(VERSION);
  
  tft.print(F("Full Turn Steps = ")); 
  tft.println(fullTurnSteps);
  
  tft.print(F("Last Track set = ")); 
  tft.println(LastTrack);
  
  tft.print(F("Current Track is  ")); 
  tft.print(TrackName[ConfigMemHelper_config_data.CurrentTrack]);
  tft.print(F(" # "));
  tft.print(ConfigMemHelper_config_data.CurrentTrack);
  tft.print(F(" @ step  ")); 
  tft.println(getCurrentPosition());
  
  tft.print(F("Home Track is  ")); 
  tft.print(TrackName[homeTrack]);
  tft.print(F(" # "));
  tft.println(homeTrack);
  
  tft.print(F("Number of tracks set is  ")); 
  tft.println(ConfigMemHelper_config_data.attributes.TrackCount);  

  tft.print(F("Number of reference points detected is  ")); 
  tft.println(ConfigMemHelper_config_data.attributes.ReferenceCount);  
  
}

void drawTrackMatrix(int col)
{
  
  tft.setTextDatum(TL_DATUM); // Top Left is datum
  tft.println(F("Track Settings ")); 
  tft.setCursor(col+5, tft.getCursorY()+10);
  tft.println(F("Address   Front   Back   Door Present   Door Servo")); 
  tft.setCursor(col+5, tft.getCursorY()+10);
  tft.setTextDatum(TR_DATUM); // Top Right is datum, so decimal point stays in same place
  // for (int i = 0; i < (sizeof(ConfigMemHelper_config_data.Tracks) / sizeof(TrackAddress)); i++) {
  for (int i = 0; i <= (ConfigMemHelper_config_data.attributes.TrackCount); i++) {
  tft.setCursor(col+15, tft.getCursorY());
  tft.print(ConfigMemHelper_config_data.Tracks[i].address );
  tft.setCursor(col+70,tft.getCursorY());
  tft.print(ConfigMemHelper_config_data.Tracks[i].trackFront);
  tft.setCursor(col+140,tft.getCursorY());
  tft.print(ConfigMemHelper_config_data.Tracks[i].trackBack);
  tft.setCursor(col+210,tft.getCursorY());
  tft.print(ConfigMemHelper_config_data.Tracks[i].doorPresent);
  tft.setCursor(col+280,tft.getCursorY());
  tft.println(ConfigMemHelper_config_data.Tracks[i].servoNumber);
    }
}

void listServos(int col)
{
  // tft.setTextDatum(TL_DATUM); // Top Left is datum
  // tft.setCursor(col, tft.getCursorY());
  // tft.println(F("Servo Settings ")); 
  // tft.setCursor(col, tft.getCursorY());
  // tft.println(F("Address   Minimum   Maximum   Door position")); 
  // tft.setTextDatum(TR_DATUM); // Top Right is datum, so decimal point stays in same place
  // for (int i = 0; i < (sizeof(Servos) / sizeof(ServoAddress)); i++) {
  // tft.setCursor((HRES/2)+15, tft.getCursorY());
  // tft.print(Servos[i].address );
  // tft.setCursor((HRES/2)+70,tft.getCursorY());
  // tft.print(Servos[i].ServoMin);
  // tft.setCursor((HRES/2)+140,tft.getCursorY());
  // tft.print(Servos[i].ServoMax);
  // tft.setCursor((HRES/2)+210,tft.getCursorY());
  // tft.println(Servos[i].Position);
  //   }
}

void listReverences(int col)
{
  tft.setTextDatum(TL_DATUM); // Top Left is datum
  tft.setCursor(col, tft.getCursorY()+10);
  tft.println(F("Reference Points ")); 
  tft.setCursor(col, tft.getCursorY());
  tft.println(F("Number  Forward steps   Reverse steps")); 
  tft.setTextDatum(TR_DATUM); // Top Right is datum, so decimal point stays in same place
  for (int i = 0; i < (sizeof(References) / sizeof(ReferenceStep)); i++) {
  tft.setCursor(col+25, tft.getCursorY());
  tft.print(i);
  tft.setCursor(col+70,tft.getCursorY());
  tft.print(ConfigMemHelper_config_data.References[i].stepsForward);
  tft.setCursor(col+180,tft.getCursorY());
  tft.println(ConfigMemHelper_config_data.References[i].stepsReverse);
    }
}

void drawTurnTable()
{
  int32_t xC = TT_CX, yC = TT_CY, rad = TT_RAD;
  uint32_t  fg_color,  bg_color;
  fg_color = TFT_WHITE;
  bg_color = TFT_BLACK;

#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // Layer 0: static background — ring + all track lines.
  // Drawn once here; never erased by bridge animation.
  tft.selectCanvas(0);
#endif

  tft.fillCircle(TT_CX, TT_CY, (TT_RAD+(TT_S_SPACE*2)+TT_S_WIDTH + 5), TFT_BLACK);
  tft.drawSmoothCircle(xC, yC, rad, fg_color, bg_color);

#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // Tracks go on Layer 0 so bridge animation on Layer 1 never erases them.
  if (fullTurnSteps != 0) {
    drawTracks();
  }
  // Freeze Layer 0 as the compositor's read-only background source,
  // then switch to Layer 1 for all subsequent bridge/shack draws.
  tft.freezeBackground();
  tft.selectCanvas(1);
  tft.clearCanvas();
#endif

  if (fullTurnSteps != 0) {
    drawBridge((absPosition(getCurrentPosition())*360)/fullTurnSteps);
  }
}


void drawBridge(float angle)
{
  angle = angle + TT_ROTATION - 180;

int32_t xC = TT_CX, yC = TT_CY, offset = TT_B_WIDTH, side = TT_B_WIDTH*2;
#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // BTE-wipe Layer 1 only — Layer 0 tracks/ring are untouched.
  tft.clearCanvas();
#else
  // TFT_eSPI modes: erase the bridge circle area on the single framebuffer.
  // Callers that want tracks preserved must call drawTracks() after drawBridge().
  tft.fillCircle(TT_CX, TT_CY, (TT_RAD-2), TFT_BLACK);
#endif

float length = TT_DIA - 25, width = TT_B_WIDTH;
float CosAngle = - cos(angle*0.01745329252);
float SineAngle = sin(angle*0.01745329252);
float CPtBackX = xC - (CosAngle * length / 2);
float CPtBackY = yC - (SineAngle * length / 2);
float CPtFrontX = xC + (CosAngle * length / 2);
float CPtFrontY = yC + (SineAngle * length / 2);

float BPt1X = CPtBackX + (SineAngle * width / 2);
float BPt1Y = CPtBackY - (CosAngle * width / 2);
float BPt2X = CPtBackX - (SineAngle * width / 2);
float BPt2Y = CPtBackY + (CosAngle * width / 2);
float BPt3X = CPtFrontX - (SineAngle * width / 2);
float BPt3Y = CPtFrontY + (CosAngle * width / 2);
float BPt4X = CPtFrontX + (SineAngle * width / 2);
float BPt4Y = CPtFrontY - (CosAngle * width / 2);

setHotSpot8(1,BPt1X, BPt1Y, BPt2X, BPt2Y,BPt3X, BPt3Y, BPt4X, BPt4Y);
// Draw an anti-aliased wide line from ax,ay to bx,by width wd with radiused ends (radius is wd/2)
// If bg_color is not included the background pixel colour will be read from TFT or sprite
//tft.drawWideLine(float ax, float ay, float bx, float by, float wd, uint32_t fg_color, uint32_t bg_color = 0x00FFFFFF);
// draw bridge ends
tft.drawWideLine(BPt1X, BPt1Y, BPt2X, BPt2Y, 8, TFT_BLUE,   TFT_BLACK);
tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 8, TFT_YELLOW, TFT_BLACK);
// draw bridge section
length = TT_DIA - 40;
 CPtBackX = xC - (CosAngle * length / 2);
 CPtBackY = yC - (SineAngle * length / 2);
 CPtFrontX = xC + (CosAngle * length / 2);
 CPtFrontY = yC + (SineAngle * length / 2);

 BPt1X = CPtBackX + (SineAngle * width / 2);
 BPt1Y = CPtBackY - (CosAngle * width / 2);
 BPt2X = CPtBackX - (SineAngle * width / 2);
 BPt2Y = CPtBackY + (CosAngle * width / 2);
 BPt3X = CPtFrontX - (SineAngle * width / 2);
 BPt3Y = CPtFrontY + (CosAngle * width / 2);
 BPt4X = CPtFrontX + (SineAngle * width / 2);
 BPt4Y = CPtFrontY - (CosAngle * width / 2);
 switch (ConfigMemHelper_config_data.consumer_status[NUM_EVENT])
 {
    case EVENT_STATUS_UNKNOWN:
      tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 4, RailColor, TFT_BLACK);
      tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 4, RailColor, TFT_BLACK);
      break;

    case EVENT_STATUS_SET:
      tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 4, TFT_RED,   TFT_BLACK);
      tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 4, TFT_RED,   TFT_BLACK);
      break;

    case EVENT_STATUS_CLEAR:
      tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 4, TFT_GREEN, TFT_BLACK);
      tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 4, TFT_GREEN, TFT_BLACK);
      break;
  }

// draw track occupancy and railcom info
char buf[20];
  if (_RailCom[0].occupied) {
      // e.g., draw "Loco 42 (Fwd)" next to the track label
      sprintf(buf, "%d%s",
          _RailCom[0].dcc_address,
          _RailCom[0].direction == dcc_detector_occupied_forward ? " Fwd" :
          _RailCom[0].direction == dcc_detector_occupied_reverse ? " Rev" : "");
  } else {
      sprintf(buf, "---");  // track empty
  }
  tft.setTextDatum(MC_DATUM);  // Set text plotting reference datum to Middle Center
  tft.setTextPadding(tft.textWidth("999999999", 2)); // get the width of the text in pixels
  tft.drawString(buf, xC, yC, 2);  // draw the known loco on the track if occupied, or "---" if empty

float CPtShackX = BPt1X + (CosAngle * offset);
float CPtShackY = BPt1Y + (SineAngle * offset);
float SPt1X = CPtShackX + (SineAngle * side);
float SPt1Y = CPtShackY - (CosAngle * side);
float SPt2X = SPt1X + (CosAngle * side);
float SPt2Y = SPt1Y + (SineAngle * side);
float SPt3X = CPtShackX + (CosAngle * side);
float SPt3Y = CPtShackY + (SineAngle * side);
 
// draw bridge shack


  if (fullTurnSteps != 0) {
    drawShack((absPosition(getCurrentPosition())*360)/fullTurnSteps);
  }

// tft.drawWideLine(CPtShackX, CPtShackY, SPt1X, SPt1Y, 2, TFT_RED);
// tft.drawWideLine(SPt1X, SPt1Y, SPt2X, SPt2Y, 2, TFT_RED);
// tft.drawWideLine(SPt2X, SPt2Y, SPt3X, SPt3Y, 2, TFT_RED);
// tft.drawWideLine(SPt3X,SPt3Y,CPtShackX, CPtShackY, 2, TFT_RED);
// if (pixelsOn) tft.fillCircle((SPt1X+SPt3X)/2, (SPt1Y+SPt3Y)/2, TT_B_WIDTH/2, TFT_YELLOW);

setHotSpot8(2,CPtShackX, CPtShackY, SPt1X, SPt1Y,SPt2X, SPt2Y, SPt3X, SPt3Y);


tft.setTextDatum(ML_DATUM);  // Set text plotting reference datum to Middle Left
tft.setTextPadding(tft.textWidth("9999999999999999999999999", 2)); // get the width of the text in pixels
// Defensive clamp — CurrentTrack is now sanitized in ConfigMemHelper_read(),
// but this is the exact call site that rendered stray CDI text out of
// adjacent flash when it wasn't, so it gets its own belt-and-suspenders guard.
{
  uint8_t safeTrack = ConfigMemHelper_config_data.CurrentTrack;
  if (safeTrack > MAX_TRACKS - 1) safeTrack = 0;
  tft.drawString(TrackName[safeTrack], 80, VRES/2, 2);  // draw the name of the track
}
}

void drawShack(float angle)
{
  angle = angle + TT_ROTATION - 180;

int32_t xC = TT_CX, yC = TT_CY, offset = TT_B_WIDTH, side = TT_B_WIDTH*2;

float length = TT_DIA - 40, width = TT_B_WIDTH;
float CosAngle = - cos(angle*0.01745329252);
float SineAngle = sin(angle*0.01745329252);
float CPtBackX = xC - (CosAngle * length / 2);
float CPtBackY = yC - (SineAngle * length / 2);
float BPt1X = CPtBackX + (SineAngle * width / 2);
float BPt1Y = CPtBackY - (CosAngle * width / 2);
float CPtShackX = BPt1X + (CosAngle * offset);
float CPtShackY = BPt1Y + (SineAngle * offset);
float SPt1X = CPtShackX + (SineAngle * side);
float SPt1Y = CPtShackY - (CosAngle * side);
float SPt2X = SPt1X + (CosAngle * side);
float SPt2Y = SPt1Y + (SineAngle * side);
float SPt3X = CPtShackX + (CosAngle * side);
float SPt3Y = CPtShackY + (SineAngle * side);
 
// draw bridge shack
tft.drawWideLine(CPtShackX, CPtShackY, SPt1X, SPt1Y, 2, TFT_RED, TFT_BLACK);
tft.drawWideLine(SPt1X, SPt1Y, SPt2X, SPt2Y, 2, TFT_RED, TFT_BLACK);
tft.drawWideLine(SPt2X, SPt2Y, SPt3X, SPt3Y, 2, TFT_RED, TFT_BLACK);
tft.drawWideLine(SPt3X, SPt3Y, CPtShackX, CPtShackY, 2, TFT_RED, TFT_BLACK);
if (pixelsOn) 
  tft.fillCircle((SPt1X+SPt3X)/2, (SPt1Y+SPt3Y)/2, TT_B_WIDTH/2, TFT_YELLOW);
  else
  tft.fillCircle((SPt1X+SPt3X)/2, (SPt1Y+SPt3Y)/2, TT_B_WIDTH/2, TFT_BLACK);

}

void drawTracks()
{
    _railcom_dirty = false;

  // Defensive clamp — this reads attributes.TrackCount directly from NVM-
  // sourced data, independent of any clamp applied elsewhere (e.g.
  // Set_Application_Values_From_Config()). Tracks[]/tracks[] are sized
  // MAX_TRACKS; reading/drawing past that walks into adjacent memory and
  // renders whatever garbage is there as text (see LCC_NODE_STANDARD.md
  // §6.1's fillScreen gotcha note — this was the actual cause of stray
  // CDI-looking text appearing once at boot).
  uint8_t trackCount = ConfigMemHelper_config_data.attributes.TrackCount;
  if (trackCount > MAX_TRACKS - 1) trackCount = MAX_TRACKS - 1;
  for (int i = 1; i <= trackCount; i++) {
    if (fullTurnSteps != 0) {
      drawTrack(i, ((ConfigMemHelper_config_data.Tracks[i].trackFront*360)/fullTurnSteps));
    }
    // Serial.print(i);
    // Serial.print("  ");
    // Serial.print((ConfigMemHelper_config_data.Tracks[i].trackFront*360)/fullTurnSteps);
    // Serial.print(" degrees ");
    // Serial.print(ConfigMemHelper_config_data.Tracks[i].trackFront);
    // Serial.println(" steps");
  }
}

void drawTrack(int track, float angle)
//------------------------------------------
{
  angle = angle + TT_ROTATION - 180;

  int32_t xC = TT_CX, yC = TT_CY, offset = TT_S_SPACE;
  int box = (TrackBox +(track*3));
  float length = TT_DIA + TT_S_SPACE/2, width = TT_S_WIDTH;

  float CosAngle = cos(angle*0.01745329252);
  float SineAngle = - sin(angle*0.01745329252);


  length = TT_DIA;
  float CPtBackX = xC + (CosAngle * (length+(offset*0)) / 2);
  float CPtBackY = yC + (SineAngle * (length+(offset*0)) / 2);

  float BPt1X = CPtBackX + (SineAngle * width / 2);
  float BPt1Y = CPtBackY - (CosAngle * width / 2);
  float BPt2X = CPtBackX - (SineAngle * width / 2);
  float BPt2Y = CPtBackY + (CosAngle * width / 2);

  float CPtFrontX = xC + (CosAngle * (length+(offset*4)) / 2);
  float CPtFrontY = yC + (SineAngle * (length+(offset*4)) / 2);

  float BPt3X = CPtFrontX - (SineAngle * width / 2);
  float BPt3Y = CPtFrontY + (CosAngle * width / 2);
  float BPt4X = CPtFrontX + (SineAngle * width / 2);
  float BPt4Y = CPtFrontY - (CosAngle * width / 2);

  switch (ConfigMemHelper_config_data.consumer_status[NUM_TABLE_EVENTS + (track-1)*3 + 2])
  {
      case EVENT_STATUS_UNKNOWN:
        tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 2, RailColor, TFT_BLACK);
        tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 2, RailColor, TFT_BLACK);
        break;

      case EVENT_STATUS_SET:
        tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 2, TFT_RED,   TFT_BLACK);
        tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 2, TFT_RED,   TFT_BLACK);
        break;

      case EVENT_STATUS_CLEAR:
        tft.drawWideLine(BPt2X, BPt2Y, BPt3X, BPt3Y, 2, TFT_GREEN, TFT_BLACK);
        tft.drawWideLine(BPt4X, BPt4Y, BPt1X, BPt1Y, 2, TFT_GREEN, TFT_BLACK);
        break;
    }

  float CPtMidX = xC + (CosAngle * (length+(offset*.6)) / 2);
  float CPtMidY = yC + (SineAngle * (length+(offset*.6)) / 2);

  // tft.setTextColor(TFT_BLUE);
  tft.setTextDatum(MC_DATUM);  // Set text plotting reference datum to Middle Center 
  tft.setTextPadding(tft.textWidth("99", 2)); // get the width of the text in pixels
  tft.drawString(ConfigMemHelper_config_data.attributes.tracks[track].trackShort, CPtMidX, CPtMidY, 2);  // draw the short name of the track
  // tft.setTextColor(TFT_WHITE);

  // front position button (blue)
  length = TT_DIA +(offset*1.4);

  CPtFrontX = xC + (CosAngle * length / 2);
  CPtFrontY = yC + (SineAngle * length / 2);

  BPt3X = CPtFrontX - (SineAngle * width / 2);
  BPt3Y = CPtFrontY + (CosAngle * width / 2);
  BPt4X = CPtFrontX + (SineAngle * width / 2);
  BPt4Y = CPtFrontY - (CosAngle * width / 2);
  tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_BLUE, TFT_BLACK);
  setHotSpot8(box, BPt3X, BPt3Y, BPt4X, BPt4Y, BPt3X, BPt3Y, BPt4X, BPt4Y);

  // back position button (yellow)
  length = TT_DIA +(offset*2.7);
  CPtFrontX = xC + (CosAngle * (length) / 2);
  CPtFrontY = yC + (SineAngle * (length) / 2);

  BPt3X = CPtFrontX - (SineAngle * width / 2);
  BPt3Y = CPtFrontY + (CosAngle * width / 2);
  BPt4X = CPtFrontX + (SineAngle * width / 2);
  BPt4Y = CPtFrontY - (CosAngle * width / 2);
  tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_YELLOW, TFT_BLACK);
  setHotSpot8(box+1, BPt3X, BPt3Y, BPt4X, BPt4Y, BPt3X, BPt3Y, BPt4X, BPt4Y);

  // door position button (state determined)
  length = TT_DIA +(offset*4);
  CPtFrontX = xC + (CosAngle * (length) / 2);
  CPtFrontY = yC + (SineAngle * (length) / 2);
  BPt3X = CPtFrontX - (SineAngle * width / 2);
  BPt3Y = CPtFrontY + (CosAngle * width / 2);
  BPt4X = CPtFrontX + (SineAngle * width / 2);
  BPt4Y = CPtFrontY - (CosAngle * width / 2);

  _RailCom[track].dirty = false;
  if (ConfigMemHelper_config_data.attributes.tracks[track].RailCom != 0) {
    char buf[20];
    if (_RailCom[track].occupied) {
        // e.g., draw "Loco 42 (Fwd)" next to the track label
        sprintf(buf, "%d%s",
            _RailCom[track].dcc_address,
            _RailCom[track].direction == dcc_detector_occupied_forward ? " Fwd" :
            _RailCom[track].direction == dcc_detector_occupied_reverse ? " Rev" : "");
    } else {
        sprintf(buf, "---");  // track empty
    }
    tft.setTextDatum(MR_DATUM);  // Set text plotting reference datum to Middle Right
    tft.setTextPadding(tft.textWidth("9999", 2)); // get the width of the text in pixels
    tft.drawString(buf, BPt4X, BPt3Y, 2);  // draw loco if occupied, or "---" if empty
  }
  
  if (ConfigMemHelper_config_data.Tracks[track].doorPresent) {

// need to integrate with door state determined by events consumed from other node

    switch (ConfigMemHelper_config_data.producer_status[2+ConfigMemHelper_config_data.Tracks[track].servoNumber]) {

      case EVENT_STATUS_UNKNOWN:
        tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_YELLOW, TFT_BLACK);
        break;

      case EVENT_STATUS_SET:
        tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_RED,    TFT_BLACK);
        break;

      case EVENT_STATUS_CLEAR:
        tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_GREEN,  TFT_BLACK);
        break;
    }
    
    setHotSpot8(box+2, BPt3X, BPt3Y, BPt4X, BPt4Y, BPt3X, BPt3Y, BPt4X, BPt4Y);
  }
// else tft.drawWideLine(BPt3X, BPt3Y, BPt4X, BPt4Y, 9, TFT_BLACK); 

}

void setHotSpot(int box, int X1, int Y1, int X2, int Y2)
{ // sets a hotspot given two opposing points
  HotBoxes[box].screen = activeScreen;
  if (X1<X2)
  {
    HotBoxes[box].X1 = X1-T_FRINGE;
    HotBoxes[box].X2 = X2+T_FRINGE;
  }
  else
  {
    HotBoxes[box].X1 = X2-T_FRINGE;
    HotBoxes[box].X2 = X1+T_FRINGE;
  }
  if (Y1<Y2)
  {
    HotBoxes[box].Y1 = Y1-T_FRINGE;
    HotBoxes[box].Y2 = Y2+T_FRINGE;
  }
  else
  {
    HotBoxes[box].Y1 = Y2-T_FRINGE;
    HotBoxes[box].Y2 = Y1+T_FRINGE;
  }
}

void setHotSpot8(int box, int X1, int Y1, int X2, int Y2, int X3, int Y3, int X4, int Y4)
{ // sets a hotspot for a screen rectangle that encloses four points
  int tol = T_FRINGE;  
  
    // Serial.print("Box: ");
    // Serial.println(box);

  HotBoxes[box].screen = activeScreen;
  if ((X1<=X2) && (X1<=X3) && (X1<=X4))
  {
    HotBoxes[box].X1 = X1 - tol;
  }
  else if ((X2<=X1) && (X2<=X3) && (X2<=X4)) {
    HotBoxes[box].X1 = X2 - tol;
    }
    else if ((X3<=X1) && (X3<=X2) && (X3<=X4)) {
      HotBoxes[box].X1 = X3 + tol;
      }
      else{
      HotBoxes[box].X1 = X4 - tol;
      }

  if ((Y1<=Y2) && (Y1<=Y3) && (Y1<=Y4))
  {
    HotBoxes[box].Y1 = Y1 - tol;
  }
  else if ((Y2<=Y1) && (Y2<=Y3) && (Y2<=Y4)) {
    HotBoxes[box].Y1 = Y2 - tol;
    }
    else if ((Y3<=Y1) && (Y3<=Y2) && (Y3<=Y4)) {
      HotBoxes[box].Y1 = Y3 - tol;
      }
      else{
      HotBoxes[box].Y1 = Y4 - tol;
      }
    
  if ((X1>=X2) && (X1>=X3) && (X1>=X4))
  {
    HotBoxes[box].X2 = X1 + tol;
  }
  else if ((X2>=X1) && (X2>=X3) && (X2>=X4)) {
    HotBoxes[box].X2 = X2 + tol;
    }
    else if ((X3>=X1) && (X3>=X2) && (X3>=X4)) {
      HotBoxes[box].X2 = X3 + tol;
      }
      else{
      HotBoxes[box].X2 = X4 + tol;
      }
    
  if ((Y1>=Y2) && (Y1>=Y3) && (Y1>=Y4))
  {
    HotBoxes[box].Y2 = Y1 + tol;
  }
  else if ((Y2>=Y1) && (Y2>=Y3) && (Y2>=Y4)) {
    HotBoxes[box].Y2 = Y2 + tol;
    }
    else if ((Y3>=Y1) && (Y3>=Y2) && (Y3>=Y4)) {
      HotBoxes[box].Y2 = Y3 + tol;
      }
      else{
      HotBoxes[box].Y2 = Y4 + tol;
      }
    
}

// typedef struct _fttouchinfo
// {
//   int count;
//   uint16_t x[5], y[5];
//   uint8_t pressure[5], area[5];
// } TOUCHINFO;

void touchIO()
{
  if (!_displayOK) return;   // touch controller not initialised; skip

  // tp.read();
  if (tp.getSamples(&ti)) // Note this function updates coordinates stored within library variables
  {
    int tc = ti.count;
    read_started_ms = millis();      
    _changed = false;  // Debounce time has not ellapsed.
    if (read_started_ms - _last_change > _db_time)          // Debounce time ellapsed.
    {
      _last_state = _current_state;				// Save last state.
      _current_state = ti;					// Assign new state as current state .
      if (!(_current_state.x[0] == _last_state.x[0])) {_changed = true;};
      if (!(_current_state.y[0] == _last_state.y[0])) {_changed = true;};
      if (_changed) {           // State changed.
        //   Serial.println(' ');
        // Serial.print(" changed   ");  
        _last_change = read_started_ms;        // Save current millis as last change time.
        X_Coord = ti.x[0];
        Y_Coord = ti.y[0];       
        // rotatePoints(ti.x[0],ti.y[0]);
        #ifdef TT2_DEBUG 
        //   for (int i=0; i<ti.count; i++){ // for each touch point
            int i = ti.count;
            Serial.print("Count : ");Serial.print(i);
            i = 0;
            Serial.print("Touch ");Serial.print(i+1);Serial.print(": ");
            Serial.print("  x: ");Serial.print(ti.x[i]);
            Serial.print("  y: ");Serial.print(ti.y[i]);
            Serial.print("  pressure: ");Serial.print(ti.pressure[i]);
            Serial.print("  area: ");Serial.println(ti.area[i]);
            drawCross(X_Coord, Y_Coord, TFT_GREEN);  // for debugging, comment out to clean up screen in usage
          // } 
        #endif
        

        int boxCode = HotSpotBox(X_Coord,Y_Coord); 

        #ifdef TT2_DEBUG 
          Serial.print(F("DEBUG: box code: "));
          Serial.println(boxCode);
          Serial.print(F("DEBUG: active screen: "));
          Serial.println(activeScreen);
        #endif

        if (Callbacks_firmware_hold()) {   // a firmware upgrade holds the turntable (callbacks.cpp)
          Serial.println("Firmware upgrade under way: the touch is not acted on");
        } else {
          touchCommand(boxCode);
        }
      }
    }  
  }
}

void drawCross(int x, int y, unsigned int color)
{ 
    // for debugging, comment out to clean up screen in usage

  tft.drawLine(x - 3, y, x + 3, y, color);
  tft.drawLine(x, y - 3, x, y + 3, color);
}

void rotatePoints(int x, int y)
{
  switch (1){
    case 0:
      X_Coord = HRES - y;
      Y_Coord = x;
      break;
    case 1:
      X_Coord = x;
      Y_Coord = y;
      break;
    case 2:
      X_Coord = y;
      Y_Coord = VRES - x;
      break;
    case 3:
      X_Coord = HRES - x;
      Y_Coord = VRES - y;
      break;
    default:
      X_Coord = x;
      Y_Coord = y;
      break;
  }
}
int HotSpotBox(int X, int Y)
{int retcode = 0;
  Serial.print("  x: ");Serial.print(X);
  Serial.print("  y: ");Serial.print(Y);
  Serial.print("  activeScreen: ");Serial.println(activeScreen);
  Serial.print("  box13 scr:");Serial.print(HotBoxes[13].screen);
  Serial.print(" x1:");Serial.print(HotBoxes[13].X1);
  Serial.print(" y1:");Serial.print(HotBoxes[13].Y1);
  Serial.print(" x2:");Serial.print(HotBoxes[13].X2);
  Serial.print(" y2:");Serial.println(HotBoxes[13].Y2);
  if ((X>0) && (Y>0)) {
    for (int i = 0; i < (sizeof(HotBoxes) / sizeof(HotBox)); i++) {
      if ((HotBoxes[i].screen == activeScreen) && (HotBoxes[i].X1 <= X) && (X <= HotBoxes[i].X2) && (HotBoxes[i].Y1 <= Y) && (Y <= HotBoxes[i].Y2 ))
      {
        retcode = i;
        Serial.print("Match box ");Serial.print(i);Serial.print(" screen: ");Serial.print(HotBoxes[i].screen);
        Serial.print("  x1: ");Serial.print(HotBoxes[i].X1);
        Serial.print("  y1: ");Serial.print(HotBoxes[i].Y1);
        Serial.print("  x2: ");Serial.print(HotBoxes[i].X2);
        Serial.print("  y2: ");Serial.println(HotBoxes[i].Y2);
      }
    }
  }
  Serial.print("  box: ");Serial.println(retcode);
  return retcode;
}

void TurnOnPixels()   // turn on the pixels
{
    for (int i = 0; i < PixelCount; i++) {     
    strip.neoPixelSetValue(i, 255,255,255,false); 
    }
    strip.neoPixelShow();
    pixelsOn = true;
    Serial.println("On ...");
}
void TurnOffPixels()      // turn off the pixels
{
    for (int i = 0; i < PixelCount; i++) {     
    strip.neoPixelSetValue(i,0,0,0,false); 
    }
    strip.neoPixelShow();
    pixelsOn = false;
}

void TogglePixels()   // toggle the pixels
{
  uint8_t SetRed = RedLevel;
  uint8_t SetBlue = BlueLevel;
  uint8_t SetGreen = GreenLevel;
  if (pixelsOn) { 
    SetRed = 0;
    SetBlue = 0;
    SetGreen = 0;
    pixelsOn = false;
    Serial.println("Off ...");
    }
    else {
      pixelsOn = true;
    Serial.println("On ...");
    }
  for (int i = 0; i < PixelCount; i++) { 
     strip.neoPixelSetValue(i, SetRed,SetGreen,SetBlue,false);
     }    
  strip.neoPixelShow();
}

void DimmerHigh()      // set to higher intensity
{
uint8_t luminance;
  // DimON = false;
  // luminance = _HighLuminosity;
  // strip.SetLuminance(luminance); // requires different neopixel library
  // strip.Show();
  Serial.println("All Bright ...");
}
void DimmerLow()      // dim intensity
{
uint8_t luminance; 
  // DimON = true;
  // luminance = _LowLuminosity;
  // strip.SetLuminance(luminance); // requires different neopixel library
  // strip.Show();        
  Serial.println("All Dim ...");
}
void ScreenPrint(String text, int col, int row, int size)
{
  tft.setTextDatum(TL_DATUM); // Top Left is datum
  tft.setCursor(col, row, size);
  tft.print(text);
}

// ===========================================================================
//  updateBridgeAnimation — called from loop() (Core 0) every iteration.
//
//  Redraws the bridge whenever the stepper has moved ≥ 1° since the last
//  draw.  The 1° threshold prevents redundant redraws while still providing
//  smooth animation at typical stepper speeds.
//
//  RA8876_NATIVE:  drawBridge() clears Layer 1 only; track lines on Layer 0
//                  are hardware-composited and never touched.
//
//  TFT_eSPI modes: drawBridge() erases the TT interior with fillCircle, so
//                  drawTracks() is called immediately after to restore the
//                  track lines.  This adds ~N×3 drawWideLine calls per frame
//                  (N = track count) but is unavoidable without layer support.
// ===========================================================================
void updateBridgeAnimation()
{
  static float _lastAnimAngleDeg = -999.0f;  // angle at last redraw (-999 = never drawn)

  // Only run on the home page, when the step count is known, and when no
  // full-page redraw is in progress on Core 1 (two-core SPI1 race guard).
  if (activeScreen != 1 || fullTurnSteps == 0 || _display_page_drawing) {
    _lastAnimAngleDeg = -999.0f;  // force a full redraw next time we enter screen 1
    return;
  }

  // Current bridge angle in degrees [0, 360)
  float currentAngleDeg = (float)(absPosition(getCurrentPosition()) * 360)
                          / (float)fullTurnSteps;

  // Redraw threshold: 1° or one step, whichever is larger
  // (avoids divide-by-zero and sub-1° jitter on coarse-geared systems)
  float degPerStep = 360.0f / (float)fullTurnSteps;
  float threshold  = (degPerStep > 1.0f) ? degPerStep : 1.0f;

  // Shortest-path angular delta so we handle the 0°/360° wrap correctly
  float delta = currentAngleDeg - _lastAnimAngleDeg;
  if (delta >  180.0f) delta -= 360.0f;
  if (delta < -180.0f) delta += 360.0f;

  if (fabsf(delta) < threshold) {
    return;   // not enough movement yet — nothing to do
  }

  _lastAnimAngleDeg = currentAngleDeg;

  // Redraw bridge (and shack) at the new angle
  drawBridge(currentAngleDeg);

#if !defined(DISPLAY_DRIVER_RA8876_NATIVE)
  // TFT_eSPI modes: drawBridge() erased the interior; restore track lines.
  drawTracks();
#endif

  // drawBridge()'s fillCircle() erase overlaps the fast clock's draw area;
  // redraw it so it doesn't disappear every time the bridge moves.
  redrawFastClockIfKnown();
}

// ===========================================================================
//  updateDisplay — drain all display dirty flags (call once per loop())
//
//  All event callbacks mark data dirty instead of drawing immediately.
//  This function services those marks in a single, ordered pass:
//
//  1. RailCom: translate _RailCom[].dirty into per-category marks.
//  2. Home page (screen 1):
//       BRIDGE — redraw bridge interior (power-state rails + centre loco).
//                TFT_eSPI: bridge fillCircle erases tracks; drawTracks()
//                follows to restore them (also satisfies TRACKS flag).
//                RA8876_NATIVE: clearCanvas() on Layer 1 only; Layer 0
//                tracks are untouched by hardware compositing.
//       TRACKS — redraw only the individually dirty track lines.
//                RA8876_NATIVE: canvas is switched to Layer 0 for the draw
//                then restored to Layer 1 for bridge animation.
//  3. Button page (screen 2):
//       DOORS  — redraw the dirty door buttons.
//  4. Other screens — discard all pending flags.
// ===========================================================================
void updateDisplay()
{
  // ── 1. RailCom translation ────────────────────────────────────────────
  // _railcom_dirty is set by _handle_railcom_event() in callbacks.cpp.
  // RailCom[0] = turntable bridge track → shown in the bridge centre circle.
  // RailCom[t] for t ≥ 1 → shown next to each track line.
  if (_railcom_dirty) {
#ifdef OPENLCB_COMPILE_DCC_DETECTOR
    if (_RailCom[0].dirty) {
      markBridgeDirty();
      _RailCom[0].dirty = false;
    }
    for (int i = 1; i <= ConfigMemHelper_config_data.attributes.TrackCount; i++) {
      if (_RailCom[i].dirty) {
        markTrackDirty(i);
        // _RailCom[i].dirty is cleared when drawTrack() is called below
      }
    }
#endif
    _railcom_dirty = false;
  }

  // If the display didn't initialise, a full page redraw is in progress on
  // Core 1, or there is nothing pending, bail out.
  if (!_displayOK)                             return;
  if (_display_page_drawing)                   return;
  if (_display_dirty_flags == DISP_DIRTY_NONE) return;

  // ── 2. Home page ──────────────────────────────────────────────────────
  if (activeScreen == 1 && fullTurnSteps != 0) {

    // --- Bridge interior -------------------------------------------------
    // Service BRIDGE before TRACKS: on TFT_eSPI a bridge redraw also covers
    // all tracks via drawTracks(), so the TRACKS pass can be skipped.
    if (_display_dirty_flags & DISP_DIRTY_BRIDGE) {
      drawBridge((absPosition(getCurrentPosition()) * 360) / fullTurnSteps);

#if !defined(DISPLAY_DRIVER_RA8876_NATIVE)
      // TFT_eSPI: bridge fillCircle erased all tracks — restore them now.
      // This also satisfies any pending per-track dirty bits.
      drawTracks();
      for (int i = 1; i <= ConfigMemHelper_config_data.attributes.TrackCount; i++) {
#ifdef OPENLCB_COMPILE_DCC_DETECTOR
        _RailCom[i].dirty = false;
#endif
      }
      _track_dirty_mask    = 0;
      _display_dirty_flags &= ~DISP_DIRTY_TRACKS;
#endif
      _display_dirty_flags &= ~DISP_DIRTY_BRIDGE;

      // Bridge redraw overlaps the fast clock's draw area; restore it.
      redrawFastClockIfKnown();
    }

    // --- Individual track lines ------------------------------------------
    // In RA8876_NATIVE mode this runs independently of the bridge path.
    // In TFT_eSPI mode DISP_DIRTY_TRACKS was cleared above if bridge fired.
    if (_display_dirty_flags & DISP_DIRTY_TRACKS) {
#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
      // Tracks live on Layer 0; switch canvas, draw, restore to Layer 1
      tft.selectCanvas(0);
#endif
      for (int t = 1; t <= ConfigMemHelper_config_data.attributes.TrackCount; t++) {
        if (_track_dirty_mask & (1UL << t)) {
          drawTrack(t, ((ConfigMemHelper_config_data.Tracks[t].trackFront * 360) / fullTurnSteps));
#ifdef OPENLCB_COMPILE_DCC_DETECTOR
          _RailCom[t].dirty = false;
#endif
        }
      }
#if defined(DISPLAY_DRIVER_RA8876_NATIVE)
      tft.selectCanvas(1);   // restore animation layer
#endif
      _track_dirty_mask    = 0;
      _display_dirty_flags &= ~DISP_DIRTY_TRACKS;
    }

    // Discard door flags — not visible on screen 1
    _door_dirty_mask     = 0;
    _display_dirty_flags &= ~DISP_DIRTY_DOORS;
  }

  // ── 3. Button page ────────────────────────────────────────────────────
  else if (activeScreen == 2) {

    if (_display_dirty_flags & DISP_DIRTY_DOORS) {
      for (int t = 1; t <= ConfigMemHelper_config_data.attributes.TrackCount; t++) {
        if ((_door_dirty_mask & (1UL << t)) &&
            ConfigMemHelper_config_data.Tracks[t].doorPresent) {
          drawDoorButton(t);
        }
      }
      _door_dirty_mask     = 0;
      _display_dirty_flags &= ~DISP_DIRTY_DOORS;
    }

    // Discard track/bridge flags — not visible on screen 2
    _track_dirty_mask    = 0;
    _display_dirty_flags &= ~(DISP_DIRTY_TRACKS | DISP_DIRTY_BRIDGE);
  }

  // ── 4. Other screens — discard everything ─────────────────────────────
  else {
    _display_dirty_flags = DISP_DIRTY_NONE;
    _track_dirty_mask    = 0;
    _door_dirty_mask     = 0;
#ifdef OPENLCB_COMPILE_DCC_DETECTOR
    for (int i = 0; i <= ConfigMemHelper_config_data.attributes.TrackCount; i++) {
      _RailCom[i].dirty = false;
    }
#endif
  }
}