#pragma once

#include <Arduino.h>

namespace Config {

static constexpr int GPS_UART_TX_PIN = 4;
static constexpr int GPS_UART_RX_PIN = 5;
static constexpr int FC_UART_TX_PIN = 6;
static constexpr int FC_UART_RX_PIN = 7;
static constexpr int ESP8268_SOFT_TX_PIN = 15;
static constexpr int ESP8268_SOFT_RX_PIN = 16;
static constexpr int VTX_POWER_GATE_PIN = 8;
static constexpr int RX_POWER_GATE_PIN = 17;

static constexpr uint32_t DEBUG_BAUD = 115200;
static constexpr uint32_t GPS_UART_BAUD = 115200;
static constexpr uint32_t FC_UART_BAUD = 115200;
static constexpr uint32_t ESP8268_UART_BAUD = 4800;

static constexpr char WIFI_AP_SSID[] = "GPS Tester";

static constexpr char SELF_RECEIVER_TOKEN[] = "400";
static constexpr char SELF_VTX_TOKEN[] = "5800";

static constexpr uint32_t GPS_SPOOF_DURATION_MS = 30000UL;
static constexpr uint32_t COMM_TIMEOUT_MS = 20000UL;
static constexpr uint32_t RECEIVER_POWER_OFF_MS = 5000UL;
static constexpr uint32_t VTX_POWER_OFF_MS = 5000UL;
static constexpr uint32_t ESP8268_ANNOUNCE_PERIOD_MS = 1000UL;
static constexpr uint32_t GPS_SPOOF_PERIOD_MS = 1000UL;
static constexpr uint32_t DEBUG_STATE_PRINT_PERIOD_MS = 2000UL;
static constexpr uint32_t DEBUG_BEACON_LOG_PERIODIC_EVERY = 20UL;
static constexpr bool GPS_RAW_INPUT_DEBUG = true;

// On this board, HIGH = power ON and LOW = power OFF for the RX/VTX gate pins.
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
