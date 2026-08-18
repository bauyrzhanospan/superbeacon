#include <Arduino.h>

namespace {

constexpr uint32_t kDroneUartBaud = 4800;
constexpr int kDroneUartTxPin = 15;
constexpr int kDroneUartRxPin = 16;

HardwareSerial DroneUart(1);

}  // namespace

void setup() {
    Serial.begin(115200);
    DroneUart.begin(kDroneUartBaud, SERIAL_8N1, kDroneUartRxPin, kDroneUartTxPin);

    const uint32_t waitUntil = millis() + 3000;
    while (!Serial && static_cast<int32_t>(millis() - waitUntil) < 0) {
        delay(10);
    }

    Serial.println("DroneControl UART bridge ready (GPIO16 RX, GPIO15 TX, 4800 8N1)");
}

void loop() {
    while (Serial.available() > 0) {
        const uint8_t byteValue = static_cast<uint8_t>(Serial.read());
        DroneUart.write(byteValue);
        Serial.printf("TX:%02X\n", byteValue);
    }

    while (DroneUart.available() > 0) {
        const uint8_t byteValue = static_cast<uint8_t>(DroneUart.read());
        Serial.printf("%02X ", byteValue);
        if (byteValue == '\n') {
            Serial.println();
        }
    }
}