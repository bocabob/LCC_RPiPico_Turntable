/** \copyright
 * Copyright (c) 2025, Bob Gamble and Jim Kueneman
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 *  - Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 *  - Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 * \file LCC_RPiPico_Turntable.ino
 *
 * This sketch creates an OpenLcb Turntable controller node running on a
 * Raspberry Pi Pico 2 with an MCP2518 hardware CAN controller.
 *
 * @author Bob Gamble and Jim Kueneman
 * @date 23 Feb 2025
 */
/*
 * LCC Stepper Motor Turntable Controller
 *
 * Original stepper work: Alex Shepherd 2017-12-04
 * Modified for LocoNet: Bob Gamble 2022-01-21
 * EX-Turntable code: Peter Cole Oct 2023
 * Rewritten for LCC (OpenLCB): Bob Gamble 2025-01-10
 * Modified: DPH 2024, RSG 2025
 * Copyright 2019 Alex Shepherd, David Harris, and Bob Gamble
 *
 * This program uses a Raspberry Pi Pico 2 with:
 *   - MCP2518 hardware CAN controller (LCC Shield)
 *   - A4988 stepper motor driver module (Step/Dir/Enable)
 *   - Hall sensor(s) for home and bridge indexing
 *   - 800x480 parallel Touch TFT for control and status display
 *   - NeoPixel for bridge/accessory lighting
 *   - I2C EEPROM (24LC512) for persistent configuration
 *
 * The local AccelStepper copy in src/application_drivers/ contains
 * modifications — do not replace with the stock Arduino library version.
 *
 * Pin assignments are in BoardSettings.h / board_configs/BoardPins_*.h.
 */

// Board and display driver selection is in ProjectConfig.h — edit that file
// to switch boards or display drivers.  Defines set here are only visible to
// the .ino translation unit; ProjectConfig.h propagates them to all .cpp files.

#include "Arduino.h"
#include <Wire.h>
#include <stdlib.h>
#include <LibPrintf.h>

#include "BoardSettings.h"

#include "callbacks.h"
#include "openlcb_user_config.h"
#include "config_mem_helper.h"
#include "NodeIdentity.h"
#include "node_firmware.h"
#include "node_watchdog.h"

#include "src/pico/rpi_pico_drivers.h"
#include "src/pico/rpi_pico_can_drivers.h"

#include "src/drivers/canbus/can_config.h"
#include "src/openlcb/openlcb_config.h"
#include "src/openlcb/openlcb_application.h"
#include "src/utilities/mustangpeak_endian_helper.h"
#include "src/openlcb/openlcb_application_broadcast_time.h"

#include "TTvariables.h"
// Display driver selected by board config — included via DisplayDriver.h / UserInterface.h
// Include local files
#include "Turntable.h"
#include "src/application_drivers/AccelStepper.h"
#include "UserInterface.h"

// Fallback used only until the protected NVM identity block is provisioned
// (see NodeIdentity.h / LCC_NODE_STANDARD.md §7.1). Provision a permanent ID
// with the 'N' serial command rather than relying on this for new boards.
#define NODE_ID_DEFAULT 0x050101019419      // 05 01 01 01 94 ** range assigned to Bob Gamble / Southern Piedmont


////// DECLARATIONS

extern bool lastRunningState;   // Stores last running state to allow turning the stepper off after moves.

extern AccelStepper stepper;
extern bool isStepperRunning();
extern long getCurrentPosition();
extern void runStepper();
extern void disableStepper();

bool setupComplete = false;
bool StorageReady = false;

bool stepsSet;

npStrings _Strings[MAX_STRINGS];

static const can_config_t can_config = {
    .transmit_raw_can_frame  = &RPiPicoCanDriver_transmit_raw_can_frame,
    .is_tx_buffer_clear      = &RPiPicoCanDriver_is_can_tx_buffer_clear,
    .lock_shared_resources   = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources = &RPiPicoDrivers_unlock_shared_resources,
    .on_rx                   = &Callbacks_on_can_rx_callback,
    .on_tx                   = &Callbacks_on_can_tx_callback,
    .on_alias_change         = &Callbacks_alias_change_callback,
};

static const openlcb_config_t openlcb_config = {
    .lock_shared_resources           = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources         = &RPiPicoDrivers_unlock_shared_resources,
    .config_mem_read                 = &ConfigMemHelper_config_mem_read,
    .config_mem_write                = &ConfigMemHelper_config_mem_write,
    .reboot                          = &RPiPicoDrivers_reboot,
    .factory_reset                   = &Callbacks_operations_request_factory_reset,
    .freeze                          = &Callbacks_freeze,
    .unfreeze                        = &Callbacks_unfreeze,
    .firmware_write                  = &Callbacks_write_firmware,
    .on_100ms_timer                  = &Callbacks_on_100ms_timer_callback,
    .on_login_complete               = &Callbacks_on_login_complete,
    .on_consumed_event_identified    = &Callbacks_on_consumed_event_identified,
    .on_consumed_event_pcer          = &Callbacks_on_consumed_event_pcer,
    .on_broadcast_time_changed       = &Callbacks_on_broadcast_time_time_changed,
};

// Factory-reset gesture: hold Blue + Gold buttons for 2s at boot to wipe and
// reinitialize configuration memory to CDI defaults. Does NOT touch the
// protected NVM identity region above CONFIG_MEM_SIZE (§7.1) — node ID
// survives this reset, same as it survives the 'r'/'i' serial commands.
// No-op if BLUE_BUTTON_PIN/GOLD_BUTTON_PIN are unavailable on this board's
// active breakout combo (shared with another function) — see NodeConfig.h.
// Also a no-op if BUTTONS_SHARE_I2C_PINS is defined (v2.4 board): pinMode()
// on these pins after I2C has already claimed them for the NVM EEPROM would
// reclaim them from the I2C peripheral and break all NVM access for the
// rest of the boot.
// Standard design assumption (per LCC_NODE_STANDARD.md): this gesture check
// runs pre-init on Core 0, before Core 1's setup1() claims any pins for
// display/touch/stepper use (setup1() busy-waits on node_initiated, which
// is only set true at the end of setup(), after this call) — so reading
// the buttons here is always safe even when a combo permanently repurposes
// one or both pins afterward (e.g. GOLD_BUTTON_PIN / gp28 shared with
// DISPLAY_DC_PIN on the v3.0 parallel-display combo).
void _check_factory_reset_gesture(void) {
#if defined(BLUE_BUTTON_PIN) && defined(GOLD_BUTTON_PIN) && !defined(BUTTONS_SHARE_I2C_PINS)
  pinMode(BLUE_BUTTON_PIN, INPUT_PULLUP);
  pinMode(GOLD_BUTTON_PIN, INPUT_PULLUP);

  if (digitalRead(BLUE_BUTTON_PIN) != LOW || digitalRead(GOLD_BUTTON_PIN) != LOW) {
    return;  // not held — normal boot
  }

  Serial.println("Blue+Gold held at boot — hold 2s to wipe and reinitialize NVM (release to cancel)...");
  uint32_t startMs = millis();
  while (digitalRead(BLUE_BUTTON_PIN) == LOW && digitalRead(GOLD_BUTTON_PIN) == LOW) {
    if (millis() - startMs >= 2000) {
      Serial.println("Wiping configuration memory to factory defaults...");
      ConfigMemHelper_reset_config_mem();
      ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);
      NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
      Serial.println("NVM wiped and reinitialized. Continuing boot...");
      return;
    }
    delay(20);
  }
  Serial.println("Released early — factory reset cancelled.");
#endif
}

void _check_for_nvm_initialization(void) {

  Serial.println("Checking for initialized NVM");

  if (!ConfigMemHelper_nvm_is_accessible()) {
    Serial.println("FATAL: NVM not accessible - check I2C wiring, address (0x50), and pullups on SDA/SCL");
    // while (true) { delay(1000); }  // halt
  }

  // LCC_NODE_STANDARD.md §7.1 (+12): the EEPROM_VERSION marker records which layout last wrote this
  // chip's defaults (backported from LCC_RPiPico_Booster, 2026-11-25). Defaults are (re)written when
  // the first byte of configuration memory is 0xFF (a fresh chip), or when the marker holds another
  // EEPROM_VERSION (the CDI/config_mem_t layout changed). A chip with a configuration but no marker
  // yet (written by firmware from before the marker) keeps its configuration: it is taken as this
  // version and marked, so the update that brings the marker does not wipe a working node's
  // settings. If that same update also changes the layout, send 'i' once for the new defaults.
  bool blank = ConfigMemHelper_is_config_mem_reset();
  uint8_t stored_version = NodeIdentity_read_eeprom_version();

  if (!blank && stored_version == 0xFF) {

    Serial.print("No EEPROM_VERSION marker yet: keeping the configuration, marked as version ");
    Serial.println(EEPROM_VERSION);
    NodeIdentity_write_eeprom_version(EEPROM_VERSION);

#if defined(EEPROM_VERSION_APPENDED_FROM)
  } else if (!blank && stored_version == EEPROM_VERSION_APPENDED_FROM) {

    // This version only appended settings (BoardSettings.h): the settings already on the chip stay, and
    // the new ones get their defaults. From LCC_RPiPico_Booster (node_backport_plan.md Phase 4).
    Serial.print("EEPROM_VERSION ");
    Serial.print(stored_version);
    Serial.print(" -> ");
    Serial.print(EEPROM_VERSION);
    Serial.print(": keeping the configuration; defaults written from address ");
    Serial.print(EEPROM_APPENDED_ADDR);
    Serial.println(" on (what this version added)");
    if (ConfigMemHelper_write_defaults_from(OpenLcbUserConfig_node_id, EEPROM_APPENDED_ADDR)) {
      NodeIdentity_write_eeprom_version(EEPROM_VERSION);
    } else {
      Serial.println("*** writing them failed: the marker is left as it was, so the next boot tries again");
    }
#endif

  } else if (blank || stored_version != EEPROM_VERSION) {

    if (!blank) {
      Serial.print("EEPROM_VERSION changed (stored=");
      Serial.print(stored_version);
      Serial.print(", firmware=");
      Serial.print(EEPROM_VERSION);
      Serial.println(") -- resetting configuration memory");
    }

    Serial.println("Initializing Configuration Memory to 0x00");
    ConfigMemHelper_clear_config_mem();
    Serial.println("Writing default values to the Configuration Memory");
    ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);
    NodeIdentity_write_eeprom_version(EEPROM_VERSION);
    Serial.println("Defaults set...");

  } else {

    Serial.println("Configuration Memory has been previously initialized");

  }
}

// PAIRED-EVENT EXPERIMENT v2: invert an EVENT_STATUS_ value (SET<->CLEAR),
// leaving EVENT_STATUS_UNKNOWN as UNKNOWN. Used to derive eidDoorClose's
// initial registered producer status as the logical opposite of
// producer_status[2+i] (which tracks SET=open/CLEAR=closed).
static event_status_enum _invert_event_status(event_status_enum s) {
  if (s == EVENT_STATUS_SET) return EVENT_STATUS_CLEAR;
  if (s == EVENT_STATUS_CLEAR) return EVENT_STATUS_SET;
  return EVENT_STATUS_UNKNOWN;
}

void _register_producers(void) {
  int index = 0;
  OpenLcbApplication_clear_producer_eventids(OpenLcbUserConfig_node_id);

  OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.OpenAll), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  index++;
  OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.CloseAll), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  index++;
  // PAIRED-EVENT EXPERIMENT v2: register both eidDoorOpen and eidDoorClose as
  // producers — Turntable commands the door by producing whichever one it
  // sends (see produceDoor()), and this same registration lets Roundhouse (as
  // consumer) receive it. producer_status[2+i] already tracks SET=open/
  // CLEAR=closed, so eidDoorOpen mirrors it directly and eidDoorClose mirrors
  // its inverse.
  for (int i = 0; i < ConfigMemHelper_config_data.attributes.DoorCount; i++) {
     OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.doors[i].eidDoorOpen), ConfigMemHelper_config_data.producer_status[index+i]);
     OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.doors[i].eidDoorClose), _invert_event_status(ConfigMemHelper_config_data.producer_status[index+i]));
  }
  index += ConfigMemHelper_config_data.attributes.DoorCount;
  OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidInterior), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  OpenLcbApplication_register_producer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidExterior), ConfigMemHelper_config_data.producer_status[index+1]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
}

bool produceLightIn()
{
  if (OpenLcbApplication_send_event_pc_report(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidInterior))) {
  // Toggle interior lights
  ToggleProducerEventStatus(ConfigMemHelper_config_data.attributes.DoorCount+2);
  return true;
  }
  return false;
}
bool produceLightEx()
{
  if (OpenLcbApplication_send_event_pc_report(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidExterior))) {
  // Toggle exterior lights
  ToggleProducerEventStatus(ConfigMemHelper_config_data.attributes.DoorCount+3);
  return true;
  }
  return false;
}
bool produceOpenAll()
{
  if (OpenLcbApplication_send_event_pc_report(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.OpenAll))) {
  // open all doors — SET means open (matches Roundhouse SetServoStatus() convention)
  for (int i = 0; i < ConfigMemHelper_config_data.attributes.DoorCount; i++) {
  ConfigMemHelper_config_data.producer_status[2+i] = EVENT_STATUS_SET;
  }
  return true;
  }
  return false;
}
bool produceCloseAll()
{
  if (OpenLcbApplication_send_event_pc_report(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.CloseAll))) {
  // close all doors — CLEAR means closed (matches Roundhouse SetServoStatus() convention)
  for (int i = 0; i < ConfigMemHelper_config_data.attributes.DoorCount; i++) {
  ConfigMemHelper_config_data.producer_status[2+i] = EVENT_STATUS_CLEAR;
  }
  return true;
  }
  return false;
}

// PAIRED-EVENT EXPERIMENT v2: send an explicit Open or Close command based on
// the currently known state, instead of a blind toggle. This is self-correcting
// even if the displayed state is stale: an explicit command always means the
// same thing regardless of what Turntable currently believes, whereas a toggle
// is relative to the door's actual physical state and can move it the wrong
// way if the two have ever diverged.
bool produceDoor(int servo)
{
  bool commandOpen = (ConfigMemHelper_config_data.producer_status[2 + servo] != EVENT_STATUS_SET);
  event_id_t targetEvent = commandOpen
      ? ConfigMemHelper_config_data.attributes.doors[servo].eidDoorOpen
      : ConfigMemHelper_config_data.attributes.doors[servo].eidDoorClose;

  if (OpenLcbApplication_send_event_pc_report(OpenLcbUserConfig_node_id, swap_endian64(targetEvent))) {
  // Optimistically set the local producer_status before the Roundhouse confirms
  // the move.  If the CAN message is lost or the servo fails, the Turntable display
  // will diverge from the actual door state.  Roundhouse's live confirmation PCER
  // (or the next LCC login's Producer Identified broadcast) is the recovery
  // mechanism that re-syncs the display to ground truth.
  ConfigMemHelper_config_data.producer_status[2 + servo] = commandOpen ? EVENT_STATUS_SET : EVENT_STATUS_CLEAR;
  _config_dirty = true;

  return true;
  }
  return false;
}

void ToggleProducerEventStatus(int eventIndex)
{
  switch (ConfigMemHelper_config_data.producer_status[eventIndex]) {   // need to read the state from the NVM to know if it is on/off/unknown when producing the producer event ID

    case EVENT_STATUS_UNKNOWN:
      ConfigMemHelper_config_data.producer_status[eventIndex] = EVENT_STATUS_SET;  // default to setting the event when it is unknown and the button is pushed, but could be set to clear if desired
      break;

    case EVENT_STATUS_SET:
      ConfigMemHelper_config_data.producer_status[eventIndex] = EVENT_STATUS_CLEAR;  // clear if it is currently set so that the next time the event is produced it will be clear
      break;

    case EVENT_STATUS_CLEAR:
      ConfigMemHelper_config_data.producer_status[eventIndex] = EVENT_STATUS_SET;  // set if it is currently clear so that the next time the event is produced it will be set
      break;
  }
  // Mark the RAM config as dirty so the 100ms timer will flush to EEPROM within
  // ~3 seconds.  Writing directly here blocks Core 0 for 200-500ms per call,
  // which stalls CAN bus processing and can corrupt the I2C bus under load.
  _config_dirty = true;
}

void _register_consumers(void) {
  int index = 0;
  OpenLcbApplication_clear_consumer_eventids(OpenLcbUserConfig_node_id);

  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.Rehome), ConfigMemHelper_config_data.consumer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.IncrementTrack), ConfigMemHelper_config_data.consumer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.DecrementTrack), ConfigMemHelper_config_data.consumer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.RotateTrack180), ConfigMemHelper_config_data.consumer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.ToggleBridgeLights), ConfigMemHelper_config_data.consumer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  index++;


  // A DCC detector's events are <detector ID>.<2-bit status><14-bit address>: 64k events
  // per detector (DCC Detector Working Note). Each RailCom range below is that whole block,
  // whatever the last two bytes of the configured event are, the same detector ID that
  // _handle_railcom_event() in callbacks.cpp matches on. A 32k range would miss the East
  // (10) and unknown-direction entry (11) events.
#define RAILCOM_DETECTOR_BLOCK_MASK 0xFFFFFFFFFFFF0000ULL

  // Register the bridge track (track 0) RailCom detector event range if configured.
  // Track 0 has no LCC command events (homing is handled by the Rehome consumer above),
  // but it may have a DCC detector on the bridge itself.
#ifdef OPENLCB_COMPILE_DCC_DETECTOR
  if (ConfigMemHelper_config_data.attributes.tracks[0].RailCom != 0) {
    OpenLcbApplication_register_consumer_range(OpenLcbUserConfig_node_id,
        swap_endian64(ConfigMemHelper_config_data.attributes.tracks[0].RailCom) & RAILCOM_DETECTOR_BLOCK_MASK,
        EVENT_RANGE_COUNT_65536);
  }
#endif

  // Register consumer events for usable tracks 1 through TrackCount.
  // Track 0 is the homing-sensor position; it has no LCC command events — homing
  // is handled by the dedicated Rehome consumer registered above.
  // The loop offset (i-1) maps track i into the zero-based consumer_status slot so
  // the contiguous consumer_status[] block is fully packed with no gap at slot 0.
  for (int i = 1; i <= ConfigMemHelper_config_data.attributes.TrackCount; i++) {
    int slot = i - 1;  // zero-based slot within the track block of consumer_status[]
    OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.tracks[i].Front),    ConfigMemHelper_config_data.consumer_status[index + slot*3]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
    OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.tracks[i].Back),     ConfigMemHelper_config_data.consumer_status[index + slot*3 + 1]);
    OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.tracks[i].Occupancy), ConfigMemHelper_config_data.consumer_status[index + slot*3 + 2]);
    // need to check if the RailCom event ID is non-zero before registering it, since it is optional and may not be set for all tracks.  If it is zero then skip registration since zero is not a valid event ID and the OpenLCB stack will reject attempts to register it, which causes the rest of the registration calls to be ignored and the expected consumer events will not be registered.
    if (ConfigMemHelper_config_data.attributes.tracks[i].RailCom != 0) {
      OpenLcbApplication_register_consumer_range(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.tracks[i].RailCom) & RAILCOM_DETECTOR_BLOCK_MASK, EVENT_RANGE_COUNT_65536);  // register the RailCom event ID as a consumer range to allow for future expansion with additional RailCom-related events if needed without requiring a firmware update to add new consumer event ID registration calls
      //extern bool OpenLcbApplication_register_consumer_range(openlcb_node_t *openlcb_node, event_id_t event_id_base, event_range_count_enum range_size);
    }
  }
  index += ConfigMemHelper_config_data.attributes.TrackCount*3;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidBridge), ConfigMemHelper_config_data.consumer_status[index]);
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidHighLuminosity_On), ConfigMemHelper_config_data.consumer_status[index]);
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidLowLuminosity_On), ConfigMemHelper_config_data.consumer_status[index]);
  index++;

  // PAIRED-EVENT EXPERIMENT v2: register eidDoorOpen/eidDoorClose as consumers
  // too (in addition to the producer registration above) — Turntable displays
  // whichever one Roundhouse confirms back on the same event ID, live via a
  // PC Event Report (the mere arrival of one specific event IS the state
  // signal here, see TurntableDoorConfirmed()) and at LCC login via the
  // Producer Identified handshake.
  for (int i = 0; i < ConfigMemHelper_config_data.attributes.DoorCount; i++) {
    OpenLcbApplication_register_consumer_eventid(
        OpenLcbUserConfig_node_id,
        swap_endian64(ConfigMemHelper_config_data.attributes.doors[i].eidDoorOpen),
        ConfigMemHelper_config_data.consumer_status[index++]);
    OpenLcbApplication_register_consumer_eventid(
        OpenLcbUserConfig_node_id,
        swap_endian64(ConfigMemHelper_config_data.attributes.doors[i].eidDoorClose),
        ConfigMemHelper_config_data.consumer_status[index++]);
  }

  // uncomment the following if you want to register consumer event IDs for the producer events as well, but it is not needed unless you want to be able to consume your own producer events (e.g. for testing or if you have a use case for it in your application)
  /*
  index = 0;
    OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.OpenAll), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.CloseAll), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  index++;
  for (int i = 0; i < ConfigMemHelper_config_data.attributes.DoorCount; i++) {
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.doors[i].eidToggle), ConfigMemHelper_config_data.producer_status[index+i]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  }
  index += ConfigMemHelper_config_data.attributes.DoorCount;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidInterior), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID
  index++;
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.eidExterior), ConfigMemHelper_config_data.producer_status[index]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the producer event ID 
  */
}

bool node_initiated = false;

void setup() {
  // put your setup code here, to run once:

  pinMode(LED_BUILTIN, OUTPUT);

  Serial.begin(115200);
  uint32_t stimer = millis();
  while (!Serial && (millis() - stimer < 3000)) {   // wait for 3 secs for USB/serial connection to be established
    delay(100);
  }

  NodeWatchdog_print_boot_report();   // loudly, if the previous reset was the watchdog

  Serial.println("Can Statemachine init.....");
  
  RPiPicoCanDriver_setup();
  RPiPicoDriver_setup();

  CanConfig_initialize(&can_config);
  OpenLcbConfig_initialize(&openlcb_config);

  Callbacks_initialize();

  Serial.println("Creating Node.....");

  uint64_t node_id = NodeIdentity_read();
  if (node_id == 0) {
    Serial.println("*** Node identity not provisioned in protected NVM ***");
    Serial.println("Using built-in default ID for this boot. Provision a permanent ID with 'N<12-hex-digit-id>' then 'Y' to confirm.");
    node_id = NODE_ID_DEFAULT;
  }
  // The upgrade over LCC is offered only when LittleFS has room for an image (node_firmware.h).
  OpenLcbUserConfig_node_id = OpenLcbConfig_create_node(node_id, NodeFirmware_node_parameters(&OpenLcbUserConfig_node_parameters));
  // do this after initialization or the I2C will not be initialized

  _check_factory_reset_gesture();

  _check_for_nvm_initialization();

  // Read the NVM into the local data structures
  Serial.println("Loading NVM values into Config Mem data variable");
  ConfigMemHelper_read(OpenLcbUserConfig_node_id, &ConfigMemHelper_config_data);
  Serial.println("Data variable loaded and ready for use");
  // TODO: need to load track variables and door variables into the local data structures as well for use in the program, or read from the NVM when needed.  The latter is simpler but less efficient.  The former is more efficient but more complex to implement and maintain.  For now, we will read from the NVM when needed.
  
  // Now use the data found in the data structures to register the current event IDs
  // need to read states from NVM to know the state when registering the consumer event IDs
  _register_consumers();
  _register_producers();

  OpenLcbApplicationBroadcastTime_setup_consumer(OpenLcbUserConfig_node_id, BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK); // initialize the fast clock

  node_initiated = true;
}


void setup1() {
  // put your setup code here, to run once:
  // while (!Serial) {}
  
  while (!node_initiated)
  {
    delay(1000);  /* wait */
    Serial.print(" . ");
  }
  
  // Run startup configuration
  setupDisplay(); 
  initializeHardware(); 

  // set defaults
  fullTurnSteps = FULL_TURN_STEPS;
  halfTurnSteps = fullTurnSteps / 2;
  
  Serial.print(fullTurnSteps);
  Serial.println(F(" default steps per revolution"));  

  // check EEPROM for saved values and initialize
  long savedSteps = getSteps();
  if (savedSteps > 0)
    {
      fullTurnSteps = savedSteps;
      halfTurnSteps = fullTurnSteps / 2;
    }

  Serial.print(fullTurnSteps);
  Serial.println(F(" saved steps per revolution"));

  // If step count explicitly defined, use that
  #ifdef FULL_STEP_COUNT
    fullTurnSteps = FULL_STEP_COUNT;  
  #endif

  if (fullTurnSteps == 0)
  {
    fullTurnSteps = FULL_TURN_STEPS;
  }
  halfTurnSteps = fullTurnSteps / 2;  

  Set_Application_Values_From_Config(OpenLcbUserConfig_node_id, &ConfigMemHelper_config_data);
  displayConfig();  // Display Turntable configuration
  notice(" ");
  notice("Display configured");

  setupStepperDriver();   // Set up the stepper driver
  notice("Stepper set up");
  lastRunningState = isStepperRunning();

	notice("Turntable Program Started");

  setupComplete = true;
  Serial.println(F("Setup zero complete"));
  // Note: setup1Complete was removed — it was declared false and never set true,
  // making while(!setup1Complete) an infinite loop that prevented Core 1 from
  // ever reaching startChecking() or loop1().
  startChecking();
  if (!stepsSet) {
    //  drawSettingsPage();
    // drawConfigPage();
    drawDiagnosticPage();
  }
  else {
    drawHomePage();
    // drawTracks() is now called inside drawHomePage() for TFT_eSPI modes (under
    // the _display_page_drawing guard) to prevent a two-core SPI1 race between
    // Core 1 (here in setup1) and Core 0's updateBridgeAnimation().  No separate
    // drawTracks() call is needed here.
    homed = 0;
    initiateHoming();
  }
  Serial.println("Loop 1 started \n");
}

// The console's two wipes of the configuration (LCC_NODE_STANDARD.md §11, Rev 32): whole words,
// "erase" (to 0xFF: the boot then writes the CDI's defaults) and "clear" (to 0x00), each confirmed
// with 'Y' within 15 s; any other key cancels. Each ends with a reboot: CDI reads and writes go
// through the RAM copy (config_mem_helper.cpp), which a wipe leaves as it was, so without the reboot
// the node and JMRI went on showing the old settings, and a CDI write then landed alone in the wiped
// EEPROM. Until 2026-11-26 they were the single letters 'r' and 'c'; an 'r' typed for 't' wiped the
// Booster's settings on its layout. Neither touches the protected region above CONFIG_MEM_SIZE
// (node ID, EEPROM_VERSION marker).
typedef enum { _WIPE_NONE = 0, _WIPE_ERASE, _WIPE_CLEAR } _wipe_t;
#define _WIPE_CONFIRM_MS 15000UL
static _wipe_t _wipe_pending = _WIPE_NONE;
static uint32_t _wipe_asked_ms = 0;

// 'e' and 'c': the rest of the line must make the word "erase" or "clear".
static void _console_wipe_word(char first) {
  char buf[16];
  size_t n = Serial.readBytesUntil('\n', buf, sizeof(buf) - 1);
  while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
    n--;
  }
  buf[n] = '\0';
  bool erase = (first == 'e');
  if (strcmp(buf, erase ? "rase" : "lear") != 0) {
    Serial.println("The configuration's wipes are whole words, \"erase\" and \"clear\" ('h' for help). Nothing done.");
    return;
  }
  NodeIdentity_cancel_provision();   // one confirmation waits at a time
  _wipe_pending = erase ? _WIPE_ERASE : _WIPE_CLEAR;
  _wipe_asked_ms = millis();
  if (erase) {
    Serial.println("erase: every byte of the configuration to 0xFF, then a reboot, and the boot writes the CDI's defaults.");
    Serial.println("  The node name and every setting go. The node ID stays (the protected region).");
  } else {
    Serial.println("clear: every byte of the configuration to 0x00, then a reboot. The node then runs on zeros");
    Serial.println("  (no name, every setting and event 0) until 'i' writes the CDI's defaults. The node ID stays.");
  }
  Serial.println("  'Y' within 15 s to go ahead; any other key cancels.");
}

static void _console_wipe_confirmed(void) {
  _wipe_t which = _wipe_pending;
  _wipe_pending = _WIPE_NONE;
  if ((uint32_t)(millis() - _wipe_asked_ms) > _WIPE_CONFIRM_MS) {
    Serial.println("Too late: more than 15 s. Nothing done; type the word again.");
    return;
  }
  if (which == _WIPE_ERASE) {
    Serial.println("Setting NVM to 0xFF (factory fresh configuration)...");
    ConfigMemHelper_reset_config_mem();
  } else {
    Serial.println("Setting NVM to 0x00...");
    ConfigMemHelper_clear_config_mem();
  }
  Serial.println("COMPLETE. Rebooting...");
  Serial.flush();
  delay(100);
  rp2040.reboot();
}

// ==== Loop One for LCC processes ==========================
void loop() {

  NodeWatchdog_core0_tick();   // this loop's heartbeat, for the hardware watchdog (node_watchdog.h)

  if (Serial.available()) {

    char ch = (char)Serial.read();

    if (_wipe_pending != _WIPE_NONE && ch != 'Y' && ch != '\r' && ch != '\n') {
      _wipe_pending = _WIPE_NONE;
      Serial.println("Configuration wipe cancelled: nothing done");
    }

    switch (ch) {
      case 'h':
        Serial.println("'h': Help");
        Serial.println("'i': Resetting NVM to CDI default values");
        Serial.println("'erase': the configuration to 0xFF, then a reboot: the boot writes the CDI's defaults (confirm with 'Y')");
        Serial.println("'clear': the configuration to 0x00, then a reboot: zeros until 'i' (confirm with 'Y')");
        Serial.println("  Neither touches the node ID.");
        Serial.println("'p': Toggle Message Logging");
        Serial.println("'m': Toggle Config Mem read/write Logging");
        Serial.println("'f': Firmware: this image's identity and CRC, and the upgrade over LCC");
        Serial.println("'w': Watchdog: its state, and the longest turn of each loop since the last 'w'");
        Serial.println("'W0' / 'W1': stop loop() / loop1() on purpose, to test the watchdog (the board resets)");
        Serial.println("'N<12 hex digits>': Provision node identity, e.g. N05.01.01.01.94.19 or N050101019419 — confirm with 'Y'");
      break;
      case 'e':
      case 'c':
        _console_wipe_word(ch);   // "erase" or "clear", then 'Y' (above)
      break;
      case 'i':
        Serial.println("Resetting NVM to default values...");
        ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);  // reset all EEPROM to CDI defined defaults
        NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
        Serial.println("Resetting NVM to default values COMPLETE");
      break;
      case 'p':
        Serial.print("Toggling Message Logging...)");
        Serial.println();
        Callbacks_toggle_log_messages(); 
      break;
      case 'm':
        Serial.print("Toggling Config Mem Logging...");
        Serial.println();
        if (ConfigMemHelper_toggle_log_access()) {
          Serial.println("Logging Access");
        } else {
          Serial.println("Not Logging Access");
        }
      break;
      case 'f':
        NodeFirmware_print_status();
      break;
      case 'w':
        NodeWatchdog_print_status();
      break;
      case 'W': {   // 'W0' or 'W1'
        char which[4];
        size_t n = Serial.readBytesUntil('\n', which, sizeof(which) - 1);
        while (n > 0 && (which[n - 1] == '\r' || which[n - 1] == ' ')) {
          n--;
        }
        NodeWatchdog_hang((n == 1 && (which[0] == '0' || which[0] == '1')) ? (uint8_t)(which[0] - '0') : 2);
      }
      break;
      case 'x':      
       Load_application_defaults(OpenLcbUserConfig_node_id);
      break;
      case 'z':
       Set_Application_Values_From_Config(OpenLcbUserConfig_node_id, &ConfigMemHelper_config_data);
      break;
      case 'N': {
        // The whole line, so nothing of it is left to run as other commands. The ID's 12 hex
        // digits may be split by dots, colons, dashes or spaces, as JMRI shows it: 05.01.01.01.94.1A.
        char line[48];
        size_t n = Serial.readBytesUntil('\n', line, sizeof(line));
        bool ok = n < sizeof(line);
        if (!ok) {
          while (Serial.available() && Serial.read() != '\n') {}   // the rest of a long line
        }
        uint64_t id = 0;
        int digits = 0;
        for (size_t i = 0; ok && i < n; i++) {
          const char c = line[i];
          if (c >= '0' && c <= '9') {
            id = (id << 4) | (uint64_t)(c - '0');
          } else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
            id = (id << 4) | (uint64_t)((c | 0x20) - 'a' + 10);
          } else {
            ok = (c == '.' || c == ':' || c == '-' || c == ' ' || c == '\r');
            continue;
          }
          digits++;
        }
        if (!ok || digits != 12) {
          Serial.println("Usage: N<12 hex digits>, e.g. N05.01.01.01.94.19 or N050101019419");
        } else {
          NodeIdentity_begin_provision(id);
          // snprintf, not Serial.printf: LibPrintf.h makes printf a macro, printf_, which Serial lacks.
          char shown[18];
          snprintf(shown, sizeof(shown), "%02X.%02X.%02X.%02X.%02X.%02X",
                   (unsigned)(id >> 40) & 0xFF, (unsigned)(id >> 32) & 0xFF, (unsigned)(id >> 24) & 0xFF,
                   (unsigned)(id >> 16) & 0xFF, (unsigned)(id >> 8) & 0xFF, (unsigned)id & 0xFF);
          Serial.print("Confirm with 'Y' to write node ID ");
          Serial.println(shown);
        }
      }
      break;
      case 'Y':
        if (_wipe_pending != _WIPE_NONE) {
          _console_wipe_confirmed();   // reboots, unless too late
        } else if (NodeIdentity_provision_pending()) {
          if (NodeIdentity_confirm_provision()) {
            // Config memory (including node-ID-based default event IDs) was
            // written using whatever ID was active at the time — NODE_ID_DEFAULT
            // if this is a fresh board provisioned before its first boot's
            // defaults were ever written. Wipe to 0xFF (fresh) so
            // _check_for_nvm_initialization() rewrites the defaults next boot
            // using the just-provisioned real ID. Safe: the identity block
            // itself lives in the protected NVM region above CONFIG_MEM_SIZE,
            // untouched by this reset.
            ConfigMemHelper_reset_config_mem();
            Serial.println("Node identity written. Rebooting to regenerate event IDs from the new node ID...");
            delay(100);
            rp2040.reboot();
          } else {
            Serial.println("Failed to write node identity.");
          }
        } else {
          Serial.println("Nothing is waiting for 'Y' (N<node ID>, erase, clear).");
        }
      break;
    };
  }

  RPiPicoCanDriver_process_receive();

  OpenLcbConfig_run();

  NodeFirmware_run();    // a firmware upgrade's "ready" retry and its 30 s timeout

  // Guard all display/touch calls until setup1() has finished initialising
  // the display (SPI1) and touch controller (Wire/I2C0).  Without this guard:
  //   - Core 0 and Core 1 race on SPI1 while setupDisplay() is still running,
  //     corrupting RA8876 transactions and potentially hanging the SPI bus.
  //   - touchIO() polls the GT9271 via Wire before Wire.begin(TOUCH_SDA,SCL)
  //     has been called; the NACK/timeout (~1 s) blocks Core 0 and starves
  //     OpenLcbConfig_run(), making the node appear absent on the LCC network.
  if (setupComplete) {

    touchIO();    // process touch input

    // Redraw bridge whenever the stepper has moved ≥ 1° since the last frame.
    // For RA8876_NATIVE this only touches Layer 1; tracks on Layer 0 are untouched.
    // For TFT_eSPI modes the function also calls drawTracks() to restore track lines
    // erased by the fillCircle erase in drawBridge().
    updateBridgeAnimation();

    // Drain all display dirty flags set by event callbacks (door state, track
    // occupancy, RailCom addresses, bridge power state, etc.).  Runs after
    // updateBridgeAnimation() so a simultaneous bridge + track update on
    // TFT_eSPI modes is handled by the bridge path covering both in one pass.
    updateDisplay();

  }

}

// ==== Loop Two for node function processes ==========================
void loop1() {
    NodeWatchdog_core1_tick();   // this loop's heartbeat; feeds the hardware watchdog while loop() runs too
    if (calibrating) calibration();    // If flag is set for calibrating, do it.
    else
    { 
      if (homed == 0)  moveHome();      // If we haven't successfully homed yet, do it.
      else
      {
        if (!isStepperRunning() && (getCurrentPosition() == 0)) MoveToTrack(homeTrack,ConfigMemHelper_config_data.BridgeOrientation);
        positionCheck();
      }
    }  


    runStepper();    // Process the stepper object continuously.

    #if defined(DISABLE_OUTPUTS_IDLE)   // If disabling on idle is enabled, disable the stepper.
      if (isStepperRunning() != lastRunningState) {
        lastRunningState = isStepperRunning();
        if (!lastRunningState) {
          disableStepper();
          // NOTE: do NOT call drawBridge() here — this is Core 1 and the display
          // SPI bus is owned by Core 0.  Calling drawBridge() from loop1() causes
          // a two-core SPI collision (confirmed via serial bisection).
          // updateBridgeAnimation() on Core 0 redraws the bridge at the stopped
          // position within one loop() iteration, so no separate call is needed.
        }
      }
    #endif

}