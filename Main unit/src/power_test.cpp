// Standalone bring-up test for the main unit power gates.
// Drives all four transistor power-gate pins (VTX1, VTX2, RX, GPS) to their ON
// level and holds them there, so the rails can be verified on the bench
// independently of the GPS/beacon logic.

#include <Arduino.h>

#include "config.h"

namespace {
const int kGatePins[] = {
    Config::VTX1_POWER_GATE_PIN,
    Config::VTX2_POWER_GATE_PIN,
    Config::RX_POWER_GATE_PIN,
    Config::GPS_POWER_GATE_PIN,
};
const char* const kGateNames[] = {"VTX1", "VTX2", "RX", "GPS"};
constexpr size_t kGateCount = sizeof(kGatePins) / sizeof(kGatePins[0]);
}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);

    for (size_t i = 0; i < kGateCount; ++i) {
        pinMode(kGatePins[i], OUTPUT);
        digitalWrite(kGatePins[i], Config::POWER_GATE_ON_LEVEL);
    }

    Serial.println();
    Serial.println("[POWER-TEST] main unit power-gate bring-up");
    for (size_t i = 0; i < kGateCount; ++i) {
        Serial.printf("[POWER-TEST] %s gate = GPIO%d -> ON\n", kGateNames[i], kGatePins[i]);
    }
    Serial.printf("[POWER-TEST] ON level = %s\n", Config::POWER_GATE_ON_LEVEL == HIGH ? "HIGH" : "LOW");
}

void loop() {
    // Re-assert every second in case anything glitched the pins, and print a
    // heartbeat so it is obvious over USB that the sketch is alive.
    for (size_t i = 0; i < kGateCount; ++i) {
        digitalWrite(kGatePins[i], Config::POWER_GATE_ON_LEVEL);
    }

    Serial.printf("[POWER-TEST] VTX1(GPIO%d) VTX2(GPIO%d) RX(GPIO%d) GPS(GPIO%d) = ON\n",
                  Config::VTX1_POWER_GATE_PIN,
                  Config::VTX2_POWER_GATE_PIN,
                  Config::RX_POWER_GATE_PIN,
                  Config::GPS_POWER_GATE_PIN);
    delay(1000);
}
