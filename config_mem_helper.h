#ifndef CONFIG_MEM_HELPER_H
#define CONFIG_MEM_HELPER_H

#include <stdint.h>
#include <stdbool.h>
#include "src/openlcb/openlcb_types.h"

/**
 * Configuration Memory Helper Functions
 * Provides utilities for reading/writing configuration memory
 */

// ===== Configuration Memory Structure =====
// Auto-generated from CDI XML via C Struct Generation Panel

#include "BoardSettings.h"
#include "TTvariables.h"

#pragma pack(push, 1)  // Byte-aligned structures

// Memory space 253, origin 0x00
#define CONFIG_START_ADDR 0x00
// Each segment's address is in cdi_layout.h, generated from CDI.xml, and config_mem_helper.cpp checks this
// struct against it. (The addresses generated here before, 2026-12-08, were 2 bytes short of CDI.xml from
// the Reset Control on: RESET_CONTROL_ADDR 0x7D, ATTRIBUTES_ADDR 0x7E, against the CDI's 127 and 128.
// Documentation/'s config_mem_map.h and config_mem_reset.c, from 2026-01-30, are kept as history only.)

typedef struct{
  // Memory space 253, origin CDI_NODE_ADDR (cdi_layout.h)
  struct {           
    char node_name[63];
    char node_description[64];
  } nodeid;
   // Memory space 253, origin CDI_RESET_CONTROL_ADDR
  struct {                             
    uint8_t flag;
  } reset_control;
  // Memory space 253, origin CDI_PARAMETERS_ADDR (CDI.xml's "Parameters" segment)
  struct {    
// Track parameters
    uint8_t TrackCount;    // int8 Number of Tracks off turntable
    uint8_t HomeTrack;    // int8 initial track location after homing
    uint8_t ReferenceCount;   // number of reference locations for correction, if false then no reference locations and correction is disabled, if true then the number of reference locations is equal to the number of tracks and they are located at the same position as the tracks
    int32_t FullTurnSteps;   // number of steps in a full turn of the turntable
  
    event_id_t Rehome;     // consumer eventID
    event_id_t IncrementTrack;    // consumer eventID
    event_id_t DecrementTrack;  // consumer eventID
    event_id_t RotateTrack180 ; // consumer eventID
    event_id_t ToggleBridgeLights;  // consumer eventID
    struct {
      char trackName[25];        // description of this Track
      char trackShort[5];        // short description of this Track
      event_id_t Front;       // consumer eventID
      event_id_t Back;       // consumer eventID
      int32_t steps;       // position
      event_id_t Occupancy;       // consumer eventID
      event_id_t RailCom;       // consumer eventID
    } tracks[MAX_TRACKS];
// Door parameters
    uint8_t DoorCount;    // int8 Number of Doors off turntable tracks
    event_id_t OpenAll;      // producer eventID
    event_id_t CloseAll;      // producer eventID
    struct {
      char doorName[16];        // description of this Door
      char doorShort[5];        // short description of this Door
      // PAIRED-EVENT EXPERIMENT v2: eidDoorOpen/eidDoorClose replace the
      // original eidToggle plus the intermediate eidDoorOpenConfirmed/
      // eidDoorClosedConfirmed pair. Each is registered as BOTH producer
      // (Turntable commands the action by producing it) and consumer
      // (Turntable displays the confirmed state Roundhouse reports back on
      // the same event) — set these (via CDI/JMRI) to the same event IDs as
      // the matching DoorOpen/DoorClose fields on the Roundhouse node.
      event_id_t eidDoorOpen;    // producer: command to open — consumer: confirmed open
      event_id_t eidDoorClose;   // producer: command to close — consumer: confirmed closed
      uint8_t TrackLocation;    // int8 number of the track where the door is located
    } doors[MAX_DOORS];
// Lights parameters
    event_id_t eidBridge;       // consumer Toggle Bridge Lights eventID
    event_id_t eidInterior;       // producer Toggle Interior Lights eventID
    event_id_t eidExterior;       // producer Toggle Exterior Lights eventID
    uint8_t HighLuminosity;    // int8 factor on brightness when dimmer is off
    event_id_t eidHighLuminosity_On;       // consumer turn Group 0 ON eventID
    uint8_t LowLuminosity;    // int8 factor on brightness when dimmer is on
    event_id_t eidLowLuminosity_On;       // consumer turn Group 0 ON eventID
  } attributes;
  
// modify as desired
// data not used by CDI 
  // Settings appended to CDI.xml go in attributes, at its end (or in a new segment struct after it),
  // before the fields below: those are this node's own, not in the CDI, so they move up.
  // BoardSettings.h's EEPROM_APPENDED_ADDR is then the first appended setting's offset, and
  // ConfigMemHelper_write_defaults_from() writes the fields below with the new settings' defaults.
  event_status_enum consumer_status[5+3*MAX_TRACKS+3+2*MAX_DOORS]; // Array to hold the state of each event (on/off/unknown); +2*MAX_DOORS for door state sync events (PAIRED-EVENT EXPERIMENT: DoorOpenConfirmed + DoorClosedConfirmed per door)
  event_status_enum producer_status[2+MAX_DOORS+2]; // Array to hold the state of each event (on/off/unknown) for the events defined in the configuration
  TrackAddress Tracks[MAX_TRACKS];
  ReferenceStep References[NumberOfReferences];
  LightAddress Lights[NumOfLights];
  uint8_t CurrentTrack; // current track location
  uint8_t BridgeOrientation; // current bridge orientation
  uint8_t MemVersion;
  // uint8_t curpos[NUM_SERVOS];
} config_mem_t;

#pragma pack(pop)


#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

// Global configuration structure instance
extern config_mem_t ConfigMemHelper_config_data;

// ===== Configuration Memory Access Functions =====

// Reads the current NVM into the passed structure; the two are in sync when it returns.
extern bool ConfigMemHelper_read(openlcb_node_t *openlcb_node, config_mem_t *config);
// Writes the current passed structure to the NVM; the two are in sync when it returns.
extern bool ConfigMemHelper_write(openlcb_node_t *openlcb_node, config_mem_t *config);
// Loads the default values for the NVM into the structure and writes them to the NVM; the two are in sync when it returns.
extern bool ConfigMemHelper_reset_and_write_default(openlcb_node_t *openlcb_node);

// Writes the CDI's defaults to the NVM from address to the end of config_mem_t, and leaves every byte
// before it: for a layout change that only appended elements (the .ino's EEPROM_VERSION check).
extern bool ConfigMemHelper_write_defaults_from(openlcb_node_t *openlcb_node, uint32_t address);

// Sets all Configuration Memory to the default 0xFF that a newly programmed device would have
extern void ConfigMemHelper_reset_config_mem(void);
// Sets all Configuration Memory to 0x00 which is a valid "cleared memory"
extern void ConfigMemHelper_clear_config_mem(void);
// Tests if the first byte of the Configuration memory is 0xFF, if so then the memory not initialized (cleared 0x00 is initialized as byte 0 is the User Name string which initialized is a null string)
extern bool ConfigMemHelper_is_config_mem_reset(void);

// Returns true if the NVM can be read successfully; false if I2C communication failed
extern bool ConfigMemHelper_nvm_is_accessible(void);

// Hooks for the OpenLcbLib that allows snooping on Config Mem writes before passing them on to the Pico Drivers to write to NVM
extern uint16_t ConfigMemHelper_config_mem_write(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer);
// Hooks for the OpenLcbLib that allows snooping on Config Mem reads before passing them on to the Pico Drivers to read from NVM
extern uint16_t ConfigMemHelper_config_mem_read(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer);

extern bool ConfigMemHelper_toggle_log_access(void);

// Called by RPiPicoDrivers_config_mem_write to keep the RAM mirror in sync with every NVM write
extern void ConfigMemHelper_mirror_write(uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer);

void Load_application_defaults(openlcb_node_t *openlcb_node);
void Set_Application_Values_From_Config(openlcb_node_t *openlcb_node, config_mem_t *config);

long getSteps();
void writeSteps(long steps);
void getTrack();
void writeTrack(uint8_t i,uint8_t Direction);
void writeCount();
void getCount();
void writeTracks();
void getTracks();
void writeReferences();
void getReferences();

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif // CONFIG_MEM_HELPER_H
