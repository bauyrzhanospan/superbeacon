#pragma once

#include <Arduino.h>

namespace Config {

// --- UART wiring ---------------------------------------------------------
// UART controller map on this board:
//   UART0 (GPIO43/44) -> USB console / logs via the onboard CH343 bridge
//   UART1 (GPIO15/16) -> DroneControl ESP link (LoRa beacon)
//   UART2 (GPIO5 RX)  -> GPS, receive only
// GPS is a parallel tap: the GPS TX line feeds both the flight controller and
// this MainUnit RX pin. MainUnit never transmits to the GPS, so only the RX
// pin is used (TX is left unassigned when the port is opened). There is no
// direct UART from MainUnit to the flight controller anymore — the FC gets the
// GPS stream on its own line.
static constexpr int GPS_UART_RX_PIN = 5;
// UART toward the DroneControl ESP (LoRa beacon link). Uses hardware UART1.
static constexpr int ESP8268_SOFT_TX_PIN = 15;
static constexpr int ESP8268_SOFT_RX_PIN = 16;

// --- Power-gate transistor switches (5V side) ----------------------------
// Four independent transistor switches: HIGH = ON, LOW = OFF.
// GPIO10-13 are free on this ESP32-S3 board (not strapping/flash/PSRAM pins).
static constexpr int VTX1_POWER_GATE_PIN = 10;  // video channel 1: 1200 MHz
static constexpr int VTX2_POWER_GATE_PIN = 11;  // video channel 2: 2400+5800 MHz
static constexpr int RX_POWER_GATE_PIN = 12;    // control receiver
static constexpr int GPS_POWER_GATE_PIN = 13;   // GPS module

static constexpr uint32_t DEBUG_BAUD = 115200;
static constexpr uint32_t GPS_UART_BAUD = 115200;
static constexpr uint32_t ESP8268_UART_BAUD = 4800;

static constexpr char WIFI_AP_SSID[] = "GPS Tester";

// --- Radio settings ------------------------------------------------------
// Only the control channel X is operator-selectable (stored in NVS). The two
// video channels are always present, so the transmitted beacon is fixed as
// "X+1200+2400+5800".
static constexpr uint16_t CONTROL_FREQ_OPTIONS_MHZ[] = {400, 800, 900};
static constexpr uint16_t DEFAULT_CONTROL_FREQ_MHZ = 400;
static constexpr char FIXED_VIDEO_TOKENS[] = "1200+2400+5800";

static constexpr char SETTINGS_NVS_NAMESPACE[] = "mainunit";
static constexpr char SETTINGS_KEY_CONTROL_FREQ[] = "ctrl_freq";

// --- Timing --------------------------------------------------------------
static constexpr uint32_t COMM_TIMEOUT_MS = 20000UL;
static constexpr uint32_t RECEIVER_POWER_OFF_MS = 3000UL;   // RX off duration
static constexpr uint32_t VTX_POWER_OFF_MS = 3000UL;        // VTX1/VTX2 off duration
static constexpr uint32_t GPS_POWER_OFF_MS = 4000UL;        // GPS off duration
// A per-constellation satellite count is only refreshed when a GSV/NAV-SAT for
// that constellation arrives. If none arrives within this window we report 0 for
// it, so the UI count drops when satellites (or a whole constellation) fall out
// of view instead of latching the last higher value.
static constexpr uint32_t GPS_SATELLITE_STALE_MS = 2000UL;
static constexpr uint32_t ESP8268_ANNOUNCE_PERIOD_MS = 1000UL;
static constexpr uint32_t DEBUG_STATE_PRINT_PERIOD_MS = 2000UL;
static constexpr uint32_t DEBUG_BEACON_LOG_PERIODIC_EVERY = 20UL;
static constexpr bool GPS_RAW_INPUT_DEBUG = true;

// On this board, HIGH = power ON and LOW = power OFF for every gate pin.
static constexpr uint8_t POWER_GATE_ON_LEVEL = HIGH;
static constexpr uint8_t POWER_GATE_OFF_LEVEL = LOW;

static constexpr uint32_t GPS_TASK_STACK_WORDS = 8192;
static constexpr UBaseType_t GPS_TASK_PRIORITY = 2;
static constexpr BaseType_t GPS_TASK_CORE = 0;

static constexpr size_t NMEA_LINE_BUFFER_SIZE = 128;
static constexpr size_t ESP_LINE_BUFFER_SIZE = 96;
static constexpr size_t UBX_MAX_PAYLOAD_SIZE = 512;
static constexpr size_t UBX_FRAME_BUFFER_SIZE = UBX_MAX_PAYLOAD_SIZE + 8;
static constexpr size_t LOCAL_BEACON_BUFFER_SIZE = 32;
static constexpr size_t WEB_HISTORY_LIMIT_HINT = 200;

}  // namespace Config
