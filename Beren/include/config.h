#pragma once
/*
 * SuperBeacon configuration
 * -------------------------
 * Adjust the SPI/GPIO pin mapping below to match your actual PCB wiring
 * (trace the SX1278 <-> ESP32 connections on your board; the values here
 * are the common default wiring used on most ESP32+SX1278 "LoRa32" style
 * boards and MUST be verified against your hardware before flashing).
 */

// ---- SX127x SPI / control pins (verify against your PCB!) ----
// ⚠️  CRITICAL: These are guesses based on common ELRS-style ESP8285/SX127x boards.
// **YOU MUST** check your actual PCB wiring with a multimeter before flashing:
// See PINOUT_CHECK.md for instructions. Wrong pins = "Radio init failed" at boot.
//
#if defined(ESP8266)
    // Common ESP8285/ESP8266 ELRS-style wiring:
    //   SCK=GPIO14, MISO=GPIO12, MOSI=GPIO13, NSS=GPIO15, RST=GPIO5, DIO0=GPIO4
    #define PIN_LORA_NSS   15
    #define PIN_LORA_SCK   14
    #define PIN_LORA_MISO  12
    #define PIN_LORA_MOSI  13
    #define PIN_LORA_RST   5
    #define PIN_LORA_DIO0  4
#else
    // Common ESP32 LoRa32-style fallback wiring
    #define PIN_LORA_NSS   5
    #define PIN_LORA_SCK   18
    #define PIN_LORA_MISO  19
    #define PIN_LORA_MOSI  23
    #define PIN_LORA_RST   14
    #define PIN_LORA_DIO0  26

    // ESP32 hardware UART2, kept for compatibility if this project is built
    // for an ESP32-based board in the future.
    #define UART_HOST_RX_PIN 16
    #define UART_HOST_TX_PIN 17
#endif

#define UART_HOST_BAUD   4800

// ---- Radio link parameters ----
// SX1278 (RFM95/96/98 class) only supports the low-frequency band,
// roughly 410-525 MHz depending on the exact part/crystal. 388 MHz is
// OUTSIDE that range and outside most countries' ISM allocations, so it
// is not used here. 433 MHz is inside the worldwide 433 MHz ISM band
// (check your local regulations/power limits, e.g. 433.05-434.79 MHz in
// EU/most of the world) and is well supported by the SX1278.
//
// Two channels are used so both ends of the link can transmit and
// receive without colliding:
//   - BEACON_TX_FREQ_MHZ: frequency THIS unit transmits its own status on
//   - BEACON_RX_FREQ_MHZ: frequency THIS unit listens on for the other
//     unit's status beacon
//
// Default: 433 MHz ISM band (common for this 433 MHz hardware, check your
// local power/bandwidth rules before use).
// To change frequency: pick any two distinct frequencies in 410-525 MHz range.
// 868/915 MHz require different hardware and will not work on SX1278.
//
// Роль зашита по папке: Beren = GroundControl (ROLE_A).
//   ROLE_A (GroundControl): TX on 450.000 MHz, RX on 455.000 MHz
// Исключение — тестовое окружение esp12e-role-tester (ROLE_TESTER).
#if defined(ROLE_B)
    #error "Beren = GroundControl. Прошивку DroneControl собирайте из Drone/DroneControl."
#endif
#if !defined(ROLE_TESTER) && !defined(ROLE_A)
    #define ROLE_A 1
#endif

#if defined(ROLE_TESTER)
    #define ROLE_NAME "SuperTester"
    #define PEER_ROLE_NAME "GroundControl + DroneControl"
    #define TESTER_GROUND_FREQ_MHZ 450.000
    #define TESTER_DRONE_FREQ_MHZ 455.000
    #define TESTER_CHANNEL_SWAP_MS 200
    #define BEACON_TX_FREQ_MHZ TESTER_GROUND_FREQ_MHZ
    #define BEACON_RX_FREQ_MHZ TESTER_DRONE_FREQ_MHZ
#elif defined(ROLE_A)
    #define ROLE_NAME "GroundControl"
    #define PEER_ROLE_NAME "DroneControl"
    #define BEACON_TX_FREQ_MHZ 450.000
    #define BEACON_RX_FREQ_MHZ 455.000
#else
    #define ROLE_NAME "DroneControl"
    #define PEER_ROLE_NAME "GroundControl"
    #define BEACON_TX_FREQ_MHZ 455.000
    #define BEACON_RX_FREQ_MHZ 450.000
#endif

// LoRa modem settings. This is a faster long-range compromise so the link
// still has good reach without stretching each packet close to a second.
// Both sides MUST run the same settings.
#define LORA_BANDWIDTH_KHZ   125.0
#define LORA_SPREADING_FACTOR 10     // 7 (fast/short range) .. 12 (slow/long range)
#define LORA_CODING_RATE      7      // 4/7
#define LORA_SYNC_WORD        0x34   // private/custom sync word (not the LoRaWAN 0x34... just a shared value both units must match)
#define LORA_TX_POWER_DBM     17     // safer near-maximum default for SX1278-class boards; usually small range loss vs 20 dBm
#define LORA_PREAMBLE_LEN     8

// GroundControl timing:
// after each accepted UART command, GroundControl stops listening to air for
// 1 second and retransmits the command as often as the radio loop can service.
#define GROUND_TX_WINDOW_MS       1000
#define GROUND_RETRANSMIT_GAP_MS  0

// DroneControl timing:
// once a mode is received over UART, it is broadcast continuously, but with a
// wider receive window between its own transmissions so it can catch commands
// from GroundControl more reliably.
#define DRONE_STATUS_PERIOD_MS    500
#define DRONE_RX_HOLD_MS          300

// Status string limits (raw text status coming from the host over UART,
// e.g. "GPS", "400", "900", "5800", or any other short token the host
// wants broadcast - the firmware does not hardcode the meaning of it)
#define STATUS_MAX_LEN        32
#define AIR_STATUS_MAX_LEN    (STATUS_MAX_LEN + 1)

// Simple framing so garbage/noise isn't mistaken for a valid packet.
// This is NOT encryption/authentication - just a sanity marker, per the
// requirement that the link stay open/unencrypted so any receiver can
// read it.
#define BEACON_MAGIC0 'S'
#define BEACON_MAGIC1 'B'
