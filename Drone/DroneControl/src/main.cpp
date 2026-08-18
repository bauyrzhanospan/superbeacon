/*
 * SuperBeacon - open (unencrypted) status beacon for FPV drones
 * ---------------------------------------------------------------
 * Hardware: ESP8285/ESP8266 or ESP32 + SX127x LoRa module
 *
 * Behaviour:
 *  1. GroundControl (ROLE_A) accepts UART commands such as "GPS", "400",
 *     "400+5800" and transmits them to the air 4 times across 1 second on
 *     450 MHz, prefixing the payload with "G" (for example "G400").
 *  2. GroundControl listens on 455 MHz for DroneControl packets prefixed
 *     with "D", strips that leading "D" and forwards the decoded command
 *     back to UART.
 *  3. DroneControl (ROLE_B) accepts UART mode commands, keeps the latest
 *     value active, and continuously broadcasts it on 455 MHz with a "D"
 *     prefix at 4 Hz.
 *  4. DroneControl listens on 450 MHz for GroundControl packets prefixed
 *     with "G", strips that leading "G" and forwards the decoded command
 *     back to UART.
 *
 * This firmware completely replaces the ExpressLRS/other stock firmware
 * that shipped on the SX1278+ESP32 module - it no longer participates in
 * an RC control link at all, it is a pure open telemetry/status beacon.
 */

#include <Arduino.h>
#include <RadioLib.h>
#include "config.h"

// Keep the serial channel clean in production. The diagnostic build enables
// these messages to inspect actual radio TX/RX behavior.
#if defined(SUPERBEACON_DEBUG)
    #define DLOG(...) Serial.printf(__VA_ARGS__)
    #define DLOGLN(s) Serial.println(s)
#else
    #define DLOG(...) ((void)0)
    #define DLOGLN(s) ((void)0)
#endif

// ---------------------------------------------------------------------
// Radio driver instance
// ---------------------------------------------------------------------
#if defined(ESP8266)
SPIClass& loraSPI = SPI;
#else
SPIClass loraSPI(VSPI);
#endif
SX1278 radio = new Module(PIN_LORA_NSS, PIN_LORA_DIO0, PIN_LORA_RST, RADIOLIB_NC, loraSPI);

#if !defined(ESP8266)
// UART toward the onboard companion computer / flight controller
HardwareSerial HostUart(2); // ESP32 UART2
#endif

struct InputState {
    char lineBuf[STATUS_MAX_LEN + 8];
    uint8_t lineLen;
};

// ---------------------------------------------------------------------
// Packet format (all little-endian, no encryption by design):
//   byte 0     : 'S'                (magic0)
//   byte 1     : 'B'                (magic1)
//   byte 2     : length of status text (0..STATUS_MAX_LEN)
//   byte 3..N  : raw status text (ASCII, not null terminated on air)
// ---------------------------------------------------------------------

static char currentStatus[STATUS_MAX_LEN + 1] = "";
static uint8_t statusLen = 0;
static bool txEnabled = false;
static uint8_t burstRemaining = 0;
static uint8_t burstSequence = 0;
static uint32_t nextBurstTxMs = 0;
static uint32_t txSequence = 0;
#if defined(ROLE_A)
static uint32_t rxMuteUntilMs = 0;
#else
static uint32_t txHoldUntilMs = 0;
#endif
static bool receiveActive = false;
#if defined(ROLE_TESTER)
static bool testerListenPrimary = true;
static uint32_t testerNextSwapMs = 0;
#endif

static volatile bool peerPacketPending = false;
static InputState usbConsoleState = {};
#if !defined(ESP8266)
static InputState hostUartState = {};
#endif

#if defined(ESP8266)
  #if defined(LED_BUILTIN_AUX)
static const int kStatusLedPin = LED_BUILTIN_AUX;
static const bool kStatusLedActiveHigh = false;
  #else
static const int kStatusLedPin = -1;
static const bool kStatusLedActiveHigh = true;
  #endif
#elif defined(LED_BUILTIN)
static const int kStatusLedPin = LED_BUILTIN;
static const bool kStatusLedActiveHigh = false;
#else
static const int kStatusLedPin = -1;
static const bool kStatusLedActiveHigh = true;
#endif

static uint32_t ledPulseUntilMs = 0;
static uint32_t lastHeartbeatMs = 0;
static bool ledOn = false;

// ------------------------- Input handling -----------------------------
static void IRAM_ATTR onPeerPacketReceived() {
    peerPacketPending = true;
}

static void startPeerReceive();

static void setStatusLed(bool on) {
    if (kStatusLedPin < 0) {
        return;
    }

    ledOn = on;
    digitalWrite(kStatusLedPin, on == kStatusLedActiveHigh ? HIGH : LOW);
}

static void pulseStatusLed(uint32_t durationMs) {
    if (kStatusLedPin < 0) {
        return;
    }

    ledPulseUntilMs = millis() + durationMs;
    setStatusLed(true);
}

static void updateStatusLed(uint32_t now) {
    if (kStatusLedPin < 0) {
        return;
    }

    if (ledPulseUntilMs != 0) {
        if ((int32_t)(now - ledPulseUntilMs) >= 0) {
            ledPulseUntilMs = 0;
            setStatusLed(false);
        }
        return;
    }

    if ((int32_t)(now - lastHeartbeatMs) >= 3000) {
        lastHeartbeatMs = now;
        setStatusLed(true);
        ledPulseUntilMs = now + 40;
    } else if (ledOn) {
        setStatusLed(false);
    }
}

static bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool equalsIgnoreCase(const char* value, uint8_t length, const char* expected) {
    for (uint8_t i = 0; i < length; ++i) {
        char a = value[i];
        char b = expected[i];
        if (b == '\0') {
            return false;
        }
        if (a >= 'a' && a <= 'z') {
            a = (char)(a - 'a' + 'A');
        }
        if (b >= 'a' && b <= 'z') {
            b = (char)(b - 'a' + 'A');
        }
        if (a != b) {
            return false;
        }
    }

    return expected[length] == '\0';
}

static void clearPendingBurst() {
    txEnabled = false;
    burstRemaining = 0;
    burstSequence = 0;
}

static bool isRxMuted(uint32_t now) {
#if defined(ROLE_A)
    return (int32_t)(now - rxMuteUntilMs) < 0;
#else
    (void)now;
    return false;
#endif
}

#if defined(ROLE_B)
static bool isTxHeld(uint32_t now) {
    return (int32_t)(now - txHoldUntilMs) < 0;
}
#endif

static void armBurstTransmission() {
    if (statusLen == 0) {
        clearPendingBurst();
        return;
    }

    txEnabled = true;
#if defined(ROLE_A)
    burstRemaining = 1;
    rxMuteUntilMs = millis() + GROUND_TX_WINDOW_MS;
    peerPacketPending = false;
    receiveActive = false;
#else
    burstRemaining = 0;
#endif
    burstSequence = 0;
    nextBurstTxMs = millis();
}

static void updateStatus(const char* status, uint8_t length, const char* sourceTag) {
    while (length > 0 && isAsciiSpace(*status)) {
        ++status;
        --length;
    }
    while (length > 0 && isAsciiSpace(status[length - 1])) {
        --length;
    }
    if (length == 0) {
        DLOG("[STATUS] %s -> ignored empty line\n", sourceTag);
        return;
    }

    if (equalsIgnoreCase(status, length, "STOP")) {
        currentStatus[0] = '\0';
        statusLen = 0;
        clearPendingBurst();
#if defined(ROLE_A)
        rxMuteUntilMs = 0;
        if (!receiveActive) {
            startPeerReceive();
        }
#else
        txHoldUntilMs = 0;
#endif
        DLOG("[STATUS] %s -> STOP (tx disabled)\n", sourceTag);
        pulseStatusLed(60);
        return;
    }

    memcpy(currentStatus, status, length);
    currentStatus[length] = '\0';
    statusLen = length;
    armBurstTransmission();
    DLOG("[STATUS] %s -> '%s' (Ground TX window %ums)\n",
              sourceTag,
              currentStatus,
              (unsigned)GROUND_TX_WINDOW_MS);
    pulseStatusLed(60);
}

static void pollInput(Stream& input, InputState& state, const char* sourceTag) {
    while (input.available()) {
        char c = (char)input.read();
        if (c == '\r' || c == '\n') {
            if (state.lineLen > 0) {
                uint8_t n = min(state.lineLen, (uint8_t)STATUS_MAX_LEN);
                if (!(state.lineBuf[0] == 'U' && state.lineLen >= 2)) {
                    updateStatus(state.lineBuf, n, sourceTag);
                }
            }
            state.lineLen = 0;
            continue;
        }

        if (state.lineLen < sizeof(state.lineBuf) - 1) {
            state.lineBuf[state.lineLen++] = c;
        }
    }
}

static void pollInputs() {
#if !defined(ESP8266)
    pollInput(HostUart, hostUartState, "UART2");
#endif

    // On ESP32 GroundControl builds, the dedicated host UART is used for input.
#if defined(ROLE_A) && !defined(ESP8266)
    return;
#else
    pollInput(Serial, usbConsoleState, "USB");
#endif
}

static bool stripPeerPrefix(const uint8_t* encodedStatus,
                            uint8_t encodedLen,
                            char* decodedStatus,
                            uint8_t* decodedLen,
                            char* prefixOut = nullptr) {
    if (encodedLen == 0) {
        return false;
    }

#if defined(ROLE_TESTER)
    if ((encodedStatus[0] != 'G' && encodedStatus[0] != 'D') || encodedLen < 2) {
        return false;
    }
    if (prefixOut != nullptr) {
        *prefixOut = (char)encodedStatus[0];
    }
#else
    const char expectedPrefix =
#if defined(ROLE_A)
        'D';
#else
        'G';
#endif

    if (encodedStatus[0] != expectedPrefix || encodedLen < 2) {
        return false;
    }
    if (prefixOut != nullptr) {
        *prefixOut = expectedPrefix;
    }
#endif

    const uint8_t prefixLength = 1;
    const uint8_t copyLength = (uint8_t)(encodedLen - prefixLength);
    memcpy(decodedStatus, encodedStatus + prefixLength, copyLength);
    decodedStatus[copyLength] = '\0';
    *decodedLen = copyLength;
    return true;
}

static bool decodePeerStatus(const uint8_t* encodedStatus,
                             uint8_t encodedLen,
                             char* decodedStatus,
                             uint8_t* decodedLen,
                             char* prefixOut = nullptr) {
    return stripPeerPrefix(encodedStatus, encodedLen, decodedStatus, decodedLen, prefixOut);
}

static void forwardPeerStatus(const char* peerStatus, float rssi, float snr, char peerPrefix = '\0') {
    char prefix = peerPrefix;
    if (prefix == '\0') {
#if defined(ROLE_TESTER)
        prefix = 'G';
#elif defined(ROLE_A)
        prefix = 'D';
#else
        prefix = 'G';
#endif
    }

    char uartLine[AIR_STATUS_MAX_LEN + 4];
    snprintf(uartLine, sizeof(uartLine), "U%c%s", prefix, peerStatus);

#if !defined(ESP8266)
    // On ESP32: send clean payload to hardware UART for the host MCU.
    HostUart.printf("%s\n", uartLine);
#endif
    (void)rssi;
    (void)snr;
    Serial.printf("%s\n", uartLine);
    pulseStatusLed(120);
}

static void startPeerReceive() {
    receiveActive = false;
#if defined(ROLE_TESTER)
    radio.setFrequency(testerListenPrimary ? TESTER_GROUND_FREQ_MHZ : TESTER_DRONE_FREQ_MHZ);
#else
    radio.setFrequency(BEACON_RX_FREQ_MHZ);
#endif
    int state = radio.startReceive();
    if (state != RADIOLIB_ERR_NONE) {
        DLOG("[RX] startReceive failed, code %d\n", state);
        return;
    }
    receiveActive = true;
}

static void handleReceivedPacket() {
    if (!receiveActive) {
        peerPacketPending = false;
        return;
    }

    if (!peerPacketPending) {
        return;
    }

    peerPacketPending = false;

    uint8_t buf[3 + AIR_STATUS_MAX_LEN];
    int state = radio.readData(buf, sizeof(buf));
    if (state == RADIOLIB_ERR_NONE) {
        size_t n = radio.getPacketLength();
        const bool isFramedPacket = n >= 3 && buf[0] == BEACON_MAGIC0 && buf[1] == BEACON_MAGIC1;

        const uint8_t* payloadPtr = nullptr;
        uint8_t payloadLen = 0;
        if (isFramedPacket) {
            payloadLen = buf[2];
            if (payloadLen > AIR_STATUS_MAX_LEN) {
                payloadLen = AIR_STATUS_MAX_LEN;
            }
            if ((size_t)(3 + payloadLen) <= n) {
                payloadPtr = &buf[3];
            }
        } else if (n > 0) {
            // Backward compatibility: accept legacy packets that contain only
            // raw ASCII payload without the SB + length wrapper.
            payloadLen = (uint8_t)min((size_t)AIR_STATUS_MAX_LEN, n);
            payloadPtr = buf;
        }

        if (payloadPtr != nullptr && payloadLen > 0) {
            char peerStatus[AIR_STATUS_MAX_LEN + 1];
            uint8_t decodedLen = 0;
            char peerPrefix = '\0';
            if (decodePeerStatus(payloadPtr, payloadLen, peerStatus, &decodedLen, &peerPrefix)) {
#if defined(ROLE_B)
                txHoldUntilMs = millis() + DRONE_RX_HOLD_MS;
                nextBurstTxMs = txHoldUntilMs;
#endif
                forwardPeerStatus(peerStatus, radio.getRSSI(), radio.getSNR(), peerPrefix);
            }
        }
    } else if (state != RADIOLIB_ERR_CRC_MISMATCH) {
        DLOG("[RX] read error %d\n", state);
    }

    startPeerReceive();
}

// ------------------------- Radio: transmit beacon ----------------------
static uint8_t encodeCurrentStatus(char* encodedStatus) {
#if defined(ROLE_A)
    encodedStatus[0] = 'G';
    memcpy(encodedStatus + 1, currentStatus, statusLen);
    encodedStatus[statusLen + 1] = '\0';
    return (uint8_t)(statusLen + 1);
#else
    encodedStatus[0] = 'D';
    memcpy(encodedStatus + 1, currentStatus, statusLen);
    encodedStatus[statusLen + 1] = '\0';
    return (uint8_t)(statusLen + 1);
#endif
}

static void transmitScheduledPacket() {
#if defined(ROLE_TESTER)
    return;
#endif

    if (!txEnabled || statusLen == 0) {
        return;
    }

#if defined(ROLE_A)
    uint32_t now = millis();
    if (!isRxMuted(now)) {
        clearPendingBurst();
        if (!receiveActive) {
            startPeerReceive();
        }
        return;
    }

    if (burstRemaining == 0) {
        return;
    }
#elif defined(ROLE_B)
    uint32_t now = millis();
    if (isTxHeld(now)) {
        if (!receiveActive) {
            startPeerReceive();
        }
        return;
    }
#else
    return;
#endif

    char encodedStatus[AIR_STATUS_MAX_LEN + 1];
    uint8_t encodedLen = encodeCurrentStatus(encodedStatus);

    uint8_t frame[3 + AIR_STATUS_MAX_LEN];
    frame[0] = BEACON_MAGIC0;
    frame[1] = BEACON_MAGIC1;
    frame[2] = encodedLen;
    memcpy(&frame[3], encodedStatus, encodedLen);

    receiveActive = false;
    radio.setFrequency(BEACON_TX_FREQ_MHZ);
    int state = radio.transmit(frame, 3 + encodedLen);
    if (state == RADIOLIB_ERR_NONE) {
        ++txSequence;
#if defined(ROLE_A)
        ++burstSequence;
        DLOG("[TX] %s burst %u uart='%s' air='%s' on %.3f MHz\n",
                      ROLE_NAME,
                      (unsigned)burstSequence,
                      currentStatus,
                      encodedStatus,
                      (double)BEACON_TX_FREQ_MHZ);
        nextBurstTxMs = millis() + GROUND_RETRANSMIT_GAP_MS;
        if (!isRxMuted(nextBurstTxMs)) {
            clearPendingBurst();
            startPeerReceive();
        } else {
            burstRemaining = 1;
        }
#else
        // DroneControl: silent periodic TX — no UART spam on every packet.
        nextBurstTxMs = millis() + DRONE_STATUS_PERIOD_MS;
        startPeerReceive();
#endif
        pulseStatusLed(120);
    } else {
        DLOG("[TX] error %d", state);
        // Decode error codes from RadioLib
        switch(state) {
            case RADIOLIB_ERR_INVALID_FREQUENCY:
                DLOGLN(" (INVALID_FREQUENCY - check SX1278 datasheet, 410-525 MHz)");
                break;
            case RADIOLIB_ERR_SPI_CMD_FAILED:
                DLOGLN(" (SPI_CMD_FAILED - check SPI pins!)");
                break;
            case RADIOLIB_ERR_INVALID_MODULATION:
                DLOGLN(" (INVALID_MODULATION)");
                break;
            default:
                DLOG(" (see RadioLib error codes)\n");
        }
    }

#if defined(ROLE_A)
    nextBurstTxMs = millis() + 10;
#else
    startPeerReceive();
#endif
}

void setup() {
    Serial.begin(UART_HOST_BAUD);
    delay(200);
    DLOGLN("\nSuperBeacon starting...");

    if (kStatusLedPin >= 0) {
        pinMode(kStatusLedPin, OUTPUT);
        setStatusLed(false);
    }

#if !defined(ESP8266)
    HostUart.begin(UART_HOST_BAUD, SERIAL_8N1, UART_HOST_RX_PIN, UART_HOST_TX_PIN);
#endif

#if defined(ESP8266)
    loraSPI.begin();
#else
    loraSPI.begin(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI, PIN_LORA_NSS);
#endif

    DLOG("Initializing radio with pins: NSS=%d, SCK=%d, MISO=%d, MOSI=%d, RST=%d, DIO0=%d\n",
                  PIN_LORA_NSS, PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI, PIN_LORA_RST, PIN_LORA_DIO0);

    int state = radio.begin(BEACON_TX_FREQ_MHZ,
                             LORA_BANDWIDTH_KHZ,
                             LORA_SPREADING_FACTOR,
                             LORA_CODING_RATE,
                             LORA_SYNC_WORD,
                             LORA_TX_POWER_DBM,
                             LORA_PREAMBLE_LEN);

    if (state != RADIOLIB_ERR_NONE) {
        DLOG("Radio init failed, code %d\n", state);
        DLOGLN("Possible causes:");
        DLOGLN("  1. Wrong SPI pins (NSS/SCK/MISO/MOSI) - check PINOUT_CHECK.md");
        DLOGLN("  2. Frequency out of range - SX1278 supports 410-525 MHz");
        DLOGLN("  3. RST/DIO0 pins wrong - module not responding");
        while (true) { delay(1000); }
    }

    DLOGLN("Radio ready.");
    DLOG("Mode: %s\n", ROLE_NAME);
    DLOG("TX freq: %.3f MHz  RX freq: %.3f MHz\n",
                  (double)BEACON_TX_FREQ_MHZ, (double)BEACON_RX_FREQ_MHZ);
#if defined(ESP8266)
    DLOG("Status input/output: USB serial on the CP210x COM port (UART0, %u 8N1).\n", (unsigned)UART_HOST_BAUD);
#else
    DLOGLN("Status input: UART2 (GPIO16/GPIO17) and USB console on the CP210x COM port.");
#endif
    DLOGLN("Send a line such as: GPS / 400 / 800 / 900 / 1200 / 2400 / 5800 / GPS+400 / 400+5800");
#if defined(ROLE_TESTER)
    DLOGLN("SuperTester alternates between 450.000 MHz and 455.000 MHz and forwards any G/D packet it hears to UART.");
    testerListenPrimary = true;
    testerNextSwapMs = millis() + TESTER_CHANNEL_SWAP_MS;
#elif defined(ROLE_A)
    DLOGLN("GroundControl mutes air RX for 1 second after each UART command and retransmits that command continuously with a leading G. Send STOP to cancel pending TX.");
#else
    DLOGLN("DroneControl waits for a UART mode after boot, then broadcasts it continuously until replaced or STOPped; after a valid air command it holds TX for 3 seconds and keeps listening.");
#endif

    radio.setPacketReceivedAction(onPeerPacketReceived);
    startPeerReceive();
    lastHeartbeatMs = millis();
}

void loop() {
    pollInputs();

    uint32_t now = millis();
#if defined(ROLE_TESTER)
    if ((int32_t)(now - testerNextSwapMs) >= 0) {
        testerListenPrimary = !testerListenPrimary;
        testerNextSwapMs = now + TESTER_CHANNEL_SWAP_MS;
        if (!receiveActive) {
            startPeerReceive();
        }
    }
#endif

    if (!isRxMuted(now)) {
        if (!receiveActive) {
            startPeerReceive();
        }
        handleReceivedPacket();
    } else {
        peerPacketPending = false;
    }

    updateStatusLed(now);
    if (txEnabled && (int32_t)(now - nextBurstTxMs) >= 0) {
#if defined(ROLE_A)
        if (burstRemaining > 0) {
            transmitScheduledPacket();
        }
#else
        transmitScheduledPacket();
#endif
    }

    delay(1);
}
