#include <Arduino.h>
#include <SoftwareSerial.h>
#include <WebServer.h>
#include <WiFi.h>
#include <stdarg.h>

#include "config.h"

namespace {

enum class GpsProtocol : uint8_t {
    Unknown = 0,
    Nmea,
    Ubx,
};

struct SatelliteCounts {
    uint8_t gps = 0;
    uint8_t glonass = 0;
    uint8_t beidou = 0;
    uint8_t galileo = 0;
};

struct UbxStreamParser {
    enum class State : uint8_t {
        WaitSync1 = 0,
        WaitSync2,
        ReadClass,
        ReadId,
        ReadLength1,
        ReadLength2,
        ReadPayload,
        ReadChecksumA,
        ReadChecksumB,
    };

    State state = State::WaitSync1;
    uint8_t messageClass = 0;
    uint8_t messageId = 0;
    uint16_t payloadLength = 0;
    uint16_t payloadIndex = 0;
    uint8_t checksumA = 0;
    uint8_t checksumB = 0;
    uint8_t receivedChecksumA = 0;
    uint8_t payload[Config::UBX_MAX_PAYLOAD_SIZE] = {};
    uint8_t rawFrame[Config::UBX_FRAME_BUFFER_SIZE] = {};
    size_t frameLength = 0;
};

enum class UbxParseResult : uint8_t {
    Pending = 0,
    Complete,
    Invalid,
};

struct NmeaBridgeBuffer {
    char sentence[Config::NMEA_LINE_BUFFER_SIZE] = {};
    size_t length = 0;
};

struct GpsBridgeState {
    bool nmeaActive = false;
    bool ubxActive = false;
    NmeaBridgeBuffer nmea;
    UbxStreamParser ubx;
};

HardwareSerial GpsUart(1);
HardwareSerial FlightControllerUart(2);
#if defined(ESP_LINK_UART0)
HardwareSerial EspLinkUart(0);
#elif defined(ESP_LINK_HARDWARE_UART_DIAGNOSTIC)
HardwareSerial EspLinkUart(1);
#else
SoftwareSerial EspLinkUart;
#endif
WebServer WebServerInstance(80);

portMUX_TYPE StateMux = portMUX_INITIALIZER_UNLOCKED;

SatelliteCounts RealSatelliteCounts;
GpsProtocol CurrentGpsProtocol = GpsProtocol::Unknown;
uint32_t SpoofGpsUntilMs = 0;
uint32_t ReceiverPowerOffUntilMs = 0;
uint32_t VtxPowerOffUntilMs = 0;

bool ReceiverPowerEnabled = true;
bool VtxPowerEnabled = true;

uint32_t LastBeaconAnnouncementMs = 0;
uint32_t BeaconAnnouncementCounter = 0;
uint32_t EspLinkReceivedByteCount = 0;
uint32_t LastGpsSpoofBurstMs = 0;
uint32_t LastGpsTrafficMs = 0;
uint32_t LastFcTrafficMs = 0;
char LocalBeaconText[Config::LOCAL_BEACON_BUFFER_SIZE] = {};
char EspLineBuffer[Config::ESP_LINE_BUFFER_SIZE] = {};
size_t EspLineLength = 0;
String RecentLogBuffer;

const IPAddress AccessPointIp(192, 168, 1, 1);
const IPAddress AccessPointSubnet(255, 255, 255, 0);

const char MainPageHtml[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="ru">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>GPS Tester</title>
  <style>
    body { font-family: Arial, sans-serif; background: #111827; color: #f9fafb; margin: 0; padding: 16px; }
    h1 { margin-top: 0; font-size: 24px; }
    .toolbar { display: flex; gap: 12px; flex-wrap: wrap; align-items: center; margin-bottom: 16px; }
    .status { padding: 8px 12px; border-radius: 999px; background: #1f2937; }
    .status.active { background: #7f1d1d; }
    button { background: #2563eb; color: white; border: none; border-radius: 8px; padding: 10px 14px; cursor: pointer; }
    .list { display: flex; flex-direction: column; gap: 12px; }
    pre { margin: 0; background: #030712; border: 1px solid #374151; border-radius: 12px; padding: 12px; white-space: pre-wrap; }
    .hint { color: #9ca3af; font-size: 13px; }
  </style>
</head>
<body>
  <h1>GPS Tester</h1>
  <div class="toolbar">
    <div id="spoof-status" class="status">Состояние: активен</div>
    <div class="hint">История хранится в браузере. Новая запись добавляется каждые 2 секунды.</div>
    <button id="clear-history" type="button">Очистить историю</button>
  </div>
  <div id="history" class="list"></div>

  <script>
    const STORAGE_KEY = 'gps-tester-history-v1';
    const HISTORY_LIMIT = 200;
    const historyRoot = document.getElementById('history');
    const spoofStatus = document.getElementById('spoof-status');
    const clearButton = document.getElementById('clear-history');

    function loadHistory() {
      try {
        const raw = localStorage.getItem(STORAGE_KEY);
        return raw ? JSON.parse(raw) : [];
      } catch (error) {
        console.error('History parse failed', error);
        return [];
      }
    }

    function saveHistory(items) {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(items.slice(0, HISTORY_LIMIT)));
    }

    function formatDate(value) {
      const pad = (v) => String(v).padStart(2, '0');
      return [
        pad(value.getDate()),
        pad(value.getMonth() + 1),
        value.getFullYear()
      ].join('.') + ' ' + [
        pad(value.getHours()),
        pad(value.getMinutes()),
        pad(value.getSeconds())
      ].join(':');
    }

    function render() {
      const items = loadHistory();
      historyRoot.innerHTML = items.map((item) => {
        return `<pre>========
Время замера: ${item.time}
GPS: ${item.gps}
GLONASS: ${item.glonass}
BEIDOU: ${item.beidou}
GALILEO: ${item.galileo}
========</pre>`;
      }).join('');
      if (!items.length) {
        historyRoot.innerHTML = '<pre>Ожидание первых данных...</pre>';
      }
    }

    async function poll() {
      const response = await fetch('/api/satellites?ts=' + Date.now(), { cache: 'no-store' });
      if (!response.ok) {
        throw new Error('HTTP ' + response.status);
      }

      const data = await response.json();
      spoofStatus.textContent = 'Состояние: активен';
      spoofStatus.classList.toggle('active', data.spoofActive);

      const items = loadHistory();
      items.unshift({
        time: formatDate(new Date()),
        gps: data.gps,
        glonass: data.glonass,
        beidou: data.beidou,
        galileo: data.galileo
      });
      saveHistory(items);
      render();
    }

    clearButton.addEventListener('click', () => {
      localStorage.removeItem(STORAGE_KEY);
      render();
    });

    render();
    poll().catch((error) => console.error('Initial poll failed', error));
    setInterval(() => {
      poll().catch((error) => console.error('Poll failed', error));
    }, 2000);
  </script>
</body>
</html>
)HTML";

bool isLater(uint32_t lhs, uint32_t rhs) {
    return static_cast<int32_t>(lhs - rhs) > 0;
}

bool isDeadlineActive(uint32_t now, uint32_t untilMs) {
    return untilMs != 0 && static_cast<int32_t>(untilMs - now) > 0;
}

bool isLinkConnected(uint32_t now, uint32_t lastSeenMs, uint32_t timeoutMs) {
    if (lastSeenMs == 0) {
        return false;
    }
    return static_cast<uint32_t>(now - lastSeenMs) < timeoutMs;
}

void trimInPlace(char* text) {
    if (text == nullptr || text[0] == '\0') {
        return;
    }

    size_t start = 0;
    size_t end = strlen(text);
    while (start < end && isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }
    while (end > start && isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }

    if (start > 0) {
        memmove(text, text + start, end - start);
    }
    text[end - start] = '\0';
}

bool equalsIgnoreCase(const char* lhs, const char* rhs) {
    if (lhs == nullptr || rhs == nullptr) {
        return false;
    }

    while (*lhs != '\0' && *rhs != '\0') {
        if (tolower(static_cast<unsigned char>(*lhs)) != tolower(static_cast<unsigned char>(*rhs))) {
            return false;
        }
        ++lhs;
        ++rhs;
    }
    return *lhs == '\0' && *rhs == '\0';
}

bool startsWithIgnoreCase(const char* text, const char* prefix) {
    if (text == nullptr || prefix == nullptr) {
        return false;
    }

    while (*prefix != '\0') {
        if (*text == '\0') {
            return false;
        }
        if (tolower(static_cast<unsigned char>(*text)) != tolower(static_cast<unsigned char>(*prefix))) {
            return false;
        }
        ++text;
        ++prefix;
    }
    return true;
}

void normalizeStatusToken(const char* input, char* output, size_t outputSize) {
    if (input == nullptr || output == nullptr || outputSize == 0) {
        return;
    }

    output[0] = '\0';
    strncpy(output, input, outputSize - 1);
    output[outputSize - 1] = '\0';
    trimInPlace(output);

    if (output[0] == 'U' && output[1] != '\0') {
        memmove(output, output + 1, strlen(output + 1) + 1);
    }

    if ((output[0] != 'G' && output[0] != 'D') || output[1] == '\0') {
        return;
    }

    const char* candidate = output + 1;
    const bool looksGps = equalsIgnoreCase(candidate, "GPS");
    const bool looksNumericMode = isdigit(static_cast<unsigned char>(candidate[0])) != 0;
    const bool looksCompositeMode = strchr(candidate, '+') != nullptr;

    if (looksGps || looksNumericMode || looksCompositeMode) {
        memmove(output, candidate, strlen(candidate) + 1);
    }
}

GpsProtocol readCurrentProtocol() {
    portENTER_CRITICAL(&StateMux);
    const GpsProtocol protocol = CurrentGpsProtocol;
    portEXIT_CRITICAL(&StateMux);
    return protocol;
}

void setCurrentProtocol(GpsProtocol protocol) {
    portENTER_CRITICAL(&StateMux);
    CurrentGpsProtocol = protocol;
    portEXIT_CRITICAL(&StateMux);
}

SatelliteCounts readRealSatelliteCounts() {
    portENTER_CRITICAL(&StateMux);
    const SatelliteCounts counts = RealSatelliteCounts;
    portEXIT_CRITICAL(&StateMux);
    return counts;
}

SatelliteCounts readPublicSatelliteCounts(uint32_t now) {
    portENTER_CRITICAL(&StateMux);
    const bool spoofActive = isDeadlineActive(now, SpoofGpsUntilMs);
    const SatelliteCounts counts = spoofActive ? SatelliteCounts{} : RealSatelliteCounts;
    portEXIT_CRITICAL(&StateMux);
    return counts;
}

bool isGpsSpoofActive(uint32_t now) {
    portENTER_CRITICAL(&StateMux);
    const bool active = isDeadlineActive(now, SpoofGpsUntilMs);
    portEXIT_CRITICAL(&StateMux);
    return active;
}

void setGpsSpoofUntil(uint32_t untilMs) {
    portENTER_CRITICAL(&StateMux);
    if (!isLater(SpoofGpsUntilMs, untilMs)) {
        SpoofGpsUntilMs = untilMs;
    }
    portEXIT_CRITICAL(&StateMux);
}

void updateConstellationCount(char constellation, uint8_t count) {
    portENTER_CRITICAL(&StateMux);
    switch (constellation) {
        case 'P':
            RealSatelliteCounts.gps = count;
            break;
        case 'L':
            RealSatelliteCounts.glonass = count;
            break;
        case 'B':
            RealSatelliteCounts.beidou = count;
            break;
        case 'A':
            RealSatelliteCounts.galileo = count;
            break;
        default:
            break;
    }
    portEXIT_CRITICAL(&StateMux);
}

void updateCountsFromNavSat(const SatelliteCounts& counts) {
    portENTER_CRITICAL(&StateMux);
    RealSatelliteCounts = counts;
    portEXIT_CRITICAL(&StateMux);
}

void setPowerPin(int pin, bool enabled) {
    digitalWrite(pin, enabled ? Config::POWER_GATE_ON_LEVEL : Config::POWER_GATE_OFF_LEVEL);
}

void appendRecentLog(const char* line) {
    if (line == nullptr) {
        return;
    }

    const size_t maxBytes = 16384;
    if (RecentLogBuffer.length() > maxBytes) {
        RecentLogBuffer.remove(0, RecentLogBuffer.length() - maxBytes);
    }
    RecentLogBuffer += line;
    RecentLogBuffer += '\n';
}

void logEvent(const char* tag, const char* format, ...) {
    char message[192] = {};
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    char fullLine[240] = {};
    snprintf(fullLine, sizeof(fullLine), "[%s] %s", tag, message);
#if !defined(ESP_LINK_UART0)
    Serial.println(fullLine);
#endif
    appendRecentLog(fullLine);
}

void announceLocalBeacon(const char* reason) {
    EspLinkUart.print(LocalBeaconText);
    EspLinkUart.print('\n');
    ++BeaconAnnouncementCounter;
    if (!equalsIgnoreCase(reason, "periodic") ||
        (BeaconAnnouncementCounter % Config::DEBUG_BEACON_LOG_PERIODIC_EVERY) == 0) {
        logEvent("ESP8268",
                 "beacon='%s' reason=%s count=%lu",
                 LocalBeaconText,
                 reason,
                 static_cast<unsigned long>(BeaconAnnouncementCounter));
    }
    LastBeaconAnnouncementMs = millis();
}

void scheduleReceiverPowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::RECEIVER_POWER_OFF_MS;
    if (!isLater(ReceiverPowerOffUntilMs, candidate)) {
        ReceiverPowerOffUntilMs = candidate;
    }
    logEvent("POWER", "receiver OFF timer started for %lu ms", static_cast<unsigned long>(Config::RECEIVER_POWER_OFF_MS));
}

void scheduleVtxPowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::VTX_POWER_OFF_MS;
    if (!isLater(VtxPowerOffUntilMs, candidate)) {
        VtxPowerOffUntilMs = candidate;
    }
    logEvent("POWER", "vtx OFF timer started for %lu ms", static_cast<unsigned long>(Config::VTX_POWER_OFF_MS));
}

void updatePowerOutputs(uint32_t now) {
    const bool receiverShouldBeOn = !isDeadlineActive(now, ReceiverPowerOffUntilMs);
    const bool vtxShouldBeOn = !isDeadlineActive(now, VtxPowerOffUntilMs);

    if (receiverShouldBeOn != ReceiverPowerEnabled) {
        ReceiverPowerEnabled = receiverShouldBeOn;
        setPowerPin(Config::RX_POWER_GATE_PIN, ReceiverPowerEnabled);
        logEvent("POWER", "receiver -> %s", ReceiverPowerEnabled ? "ON" : "OFF");
    }

    if (vtxShouldBeOn != VtxPowerEnabled) {
        VtxPowerEnabled = vtxShouldBeOn;
        setPowerPin(Config::VTX_POWER_GATE_PIN, VtxPowerEnabled);
        logEvent("POWER", "vtx -> %s", VtxPowerEnabled ? "ON" : "OFF");
    }
}

void writeNmeaSentence(const char* body) {
    uint8_t checksum = 0;
    for (const char* cursor = body; *cursor != '\0'; ++cursor) {
        checksum ^= static_cast<uint8_t>(*cursor);
    }

    FlightControllerUart.print('$');
    FlightControllerUart.print(body);
    FlightControllerUart.print('*');
    if (checksum < 16) {
        FlightControllerUart.print('0');
    }
    FlightControllerUart.print(checksum, HEX);
    FlightControllerUart.print("\r\n");
}

void writeLe16(uint8_t* target, size_t offset, uint16_t value) {
    target[offset] = static_cast<uint8_t>(value & 0xFF);
    target[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void writeLe32(uint8_t* target, size_t offset, uint32_t value) {
    target[offset] = static_cast<uint8_t>(value & 0xFF);
    target[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    target[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    target[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

void sendUbxFrame(uint8_t messageClass, uint8_t messageId, const uint8_t* payload, uint16_t payloadLength);

void forwardFlightControllerBytes(const uint8_t* bytes, size_t length) {
    if (bytes == nullptr || length == 0) {
        return;
    }
    FlightControllerUart.write(bytes, length);
}

void sendZeroUbxNavStatus(uint32_t now) {
    uint8_t navStatus[16] = {};
    writeLe32(navStatus, 0, now);
    sendUbxFrame(0x01, 0x03, navStatus, sizeof(navStatus));
}

void sendZeroUbxNavSol(uint32_t now) {
    uint8_t navSol[52] = {};
    writeLe32(navSol, 0, now);
    navSol[47] = 0;
    sendUbxFrame(0x01, 0x06, navSol, sizeof(navSol));
}

void sendZeroUbxNavPvt(uint32_t now) {
    uint8_t navPvt[92] = {};
    writeLe32(navPvt, 0, now);
    writeLe16(navPvt, 4, 2026);
    navPvt[6] = 1;
    navPvt[7] = 1;
    navPvt[20] = 0;
    navPvt[23] = 0;
    sendUbxFrame(0x01, 0x07, navPvt, sizeof(navPvt));
}

void sendZeroUbxNavSat(uint32_t now) {
    uint8_t navSat[8] = {};
    writeLe32(navSat, 0, now);
    navSat[4] = 1;
    navSat[5] = 0;
    sendUbxFrame(0x01, 0x35, navSat, sizeof(navSat));
}

void sendUbxFrame(uint8_t messageClass, uint8_t messageId, const uint8_t* payload, uint16_t payloadLength) {
    uint8_t checksumA = 0;
    uint8_t checksumB = 0;

    auto writeAndChecksum = [&](uint8_t value) {
        FlightControllerUart.write(value);
        checksumA = static_cast<uint8_t>(checksumA + value);
        checksumB = static_cast<uint8_t>(checksumB + checksumA);
    };

    FlightControllerUart.write(0xB5);
    FlightControllerUart.write(0x62);
    writeAndChecksum(messageClass);
    writeAndChecksum(messageId);
    writeAndChecksum(static_cast<uint8_t>(payloadLength & 0xFF));
    writeAndChecksum(static_cast<uint8_t>((payloadLength >> 8) & 0xFF));

    for (uint16_t index = 0; index < payloadLength; ++index) {
        writeAndChecksum(payload[index]);
    }

    FlightControllerUart.write(checksumA);
    FlightControllerUart.write(checksumB);
}

void sendZeroUbxFrames(uint32_t now) {
    sendZeroUbxNavStatus(now);
    sendZeroUbxNavSol(now);
    sendZeroUbxNavPvt(now);
    sendZeroUbxNavSat(now);
}

void sendZeroGpsBurst(uint32_t now) {
    writeNmeaSentence("GPGGA,000000.00,0000.0000,N,00000.0000,E,0,00,99.99,0.0,M,0.0,M,,");
    writeNmeaSentence("GPRMC,000000.00,V,0000.0000,N,00000.0000,E,0.0,0.0,010100,,,N");
    writeNmeaSentence("GPGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99");
    writeNmeaSentence("GLGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99");
    writeNmeaSentence("GPGSV,1,1,0");
    writeNmeaSentence("GLGSV,1,1,0");
    writeNmeaSentence("GAGSV,1,1,0");
    writeNmeaSentence("GBGSV,1,1,0");
    sendZeroUbxFrames(now);
}

bool validateNmeaChecksum(const char* sentence) {
    if (sentence == nullptr || sentence[0] != '$') {
        return false;
    }

    const char* asterisk = strchr(sentence, '*');
    if (asterisk == nullptr) {
        return true;
    }

    uint8_t checksum = 0;
    for (const char* cursor = sentence + 1; cursor < asterisk; ++cursor) {
        checksum ^= static_cast<uint8_t>(*cursor);
    }

    if (strlen(asterisk + 1) < 2) {
        return false;
    }

    char expectedText[3] = {asterisk[1], asterisk[2], '\0'};
    const long expected = strtol(expectedText, nullptr, 16);
    return checksum == static_cast<uint8_t>(expected);
}

bool copyCsvField(const char* sentence, uint8_t fieldIndex, char* target, size_t targetSize) {
    if (sentence == nullptr || target == nullptr || targetSize == 0) {
        return false;
    }

    const char* fieldStart = sentence;
    uint8_t currentIndex = 0;
    while (*fieldStart != '\0' && currentIndex < fieldIndex) {
        if (*fieldStart == ',') {
            ++currentIndex;
        }
        ++fieldStart;
    }

    if (currentIndex != fieldIndex || *fieldStart == '\0') {
        return false;
    }

    const char* fieldEnd = fieldStart;
    while (*fieldEnd != '\0' && *fieldEnd != ',' && *fieldEnd != '*') {
        ++fieldEnd;
    }

    const size_t copyLength = min(targetSize - 1, static_cast<size_t>(fieldEnd - fieldStart));
    memcpy(target, fieldStart, copyLength);
    target[copyLength] = '\0';
    return true;
}

void processNmeaSentence(const char* sentence) {
    if (!validateNmeaChecksum(sentence)) {
        return;
    }

    setCurrentProtocol(GpsProtocol::Nmea);

    char sentenceType[8] = {};
    if (!copyCsvField(sentence, 0, sentenceType, sizeof(sentenceType))) {
        return;
    }

    if (strlen(sentenceType) < 6 || sentenceType[3] != 'G' || sentenceType[4] != 'S' || sentenceType[5] != 'V') {
        return;
    }

    char totalSatellites[8] = {};
    if (!copyCsvField(sentence, 3, totalSatellites, sizeof(totalSatellites))) {
        return;
    }

    const int parsedCount = atoi(totalSatellites);
    const uint8_t safeCount = static_cast<uint8_t>(max(0, min(255, parsedCount)));

    switch (sentenceType[2]) {
        case 'P':
            updateConstellationCount('P', safeCount);
            break;
        case 'L':
            updateConstellationCount('L', safeCount);
            break;
        case 'A':
            updateConstellationCount('A', safeCount);
            break;
        case 'B':
        case 'D':
            updateConstellationCount('B', safeCount);
            break;
        default:
            break;
    }
}

void processUbxFrame(uint8_t messageClass, uint8_t messageId, const uint8_t* payload, uint16_t payloadLength) {
    if (messageClass != 0x01) {
        return;
    }

    setCurrentProtocol(GpsProtocol::Ubx);

    if (messageId != 0x35 || payloadLength < 8) {
        return;
    }

    const uint8_t numberOfSatellites = payload[5];
    const size_t expectedLength = 8U + static_cast<size_t>(numberOfSatellites) * 12U;
    if (payloadLength < expectedLength) {
        return;
    }

    SatelliteCounts counts;
    for (uint8_t index = 0; index < numberOfSatellites; ++index) {
        const size_t satelliteOffset = 8U + static_cast<size_t>(index) * 12U;
        switch (payload[satelliteOffset]) {
            case 0:
                ++counts.gps;
                break;
            case 2:
                ++counts.galileo;
                break;
            case 3:
                ++counts.beidou;
                break;
            case 6:
                ++counts.glonass;
                break;
            default:
                break;
        }
    }

    updateCountsFromNavSat(counts);
}

void resetUbxParser(UbxStreamParser& parser) {
    parser.state = UbxStreamParser::State::WaitSync1;
    parser.messageClass = 0;
    parser.messageId = 0;
    parser.payloadLength = 0;
    parser.payloadIndex = 0;
    parser.checksumA = 0;
    parser.checksumB = 0;
    parser.receivedChecksumA = 0;
    parser.frameLength = 0;
}

void updateUbxChecksum(UbxStreamParser& parser, uint8_t byteValue) {
    parser.checksumA = static_cast<uint8_t>(parser.checksumA + byteValue);
    parser.checksumB = static_cast<uint8_t>(parser.checksumB + parser.checksumA);
}

void appendUbxRawByte(UbxStreamParser& parser, uint8_t byteValue) {
    if (parser.frameLength < sizeof(parser.rawFrame)) {
        parser.rawFrame[parser.frameLength++] = byteValue;
    }
}

void startUbxFrame(UbxStreamParser& parser) {
    resetUbxParser(parser);
    parser.state = UbxStreamParser::State::WaitSync2;
    appendUbxRawByte(parser, 0xB5);
}

UbxParseResult feedUbxParser(UbxStreamParser& parser, uint8_t byteValue) {
    switch (parser.state) {
        case UbxStreamParser::State::WaitSync1:
            if (byteValue == 0xB5) {
                parser.state = UbxStreamParser::State::WaitSync2;
                appendUbxRawByte(parser, byteValue);
            }
            break;
        case UbxStreamParser::State::WaitSync2:
            appendUbxRawByte(parser, byteValue);
            if (byteValue == 0x62) {
                parser.state = UbxStreamParser::State::ReadClass;
                parser.checksumA = 0;
                parser.checksumB = 0;
            } else {
                return UbxParseResult::Invalid;
            }
            break;
        case UbxStreamParser::State::ReadClass:
            parser.messageClass = byteValue;
            appendUbxRawByte(parser, byteValue);
            updateUbxChecksum(parser, byteValue);
            parser.state = UbxStreamParser::State::ReadId;
            break;
        case UbxStreamParser::State::ReadId:
            parser.messageId = byteValue;
            appendUbxRawByte(parser, byteValue);
            updateUbxChecksum(parser, byteValue);
            parser.state = UbxStreamParser::State::ReadLength1;
            break;
        case UbxStreamParser::State::ReadLength1:
            parser.payloadLength = byteValue;
            appendUbxRawByte(parser, byteValue);
            updateUbxChecksum(parser, byteValue);
            parser.state = UbxStreamParser::State::ReadLength2;
            break;
        case UbxStreamParser::State::ReadLength2:
            parser.payloadLength |= static_cast<uint16_t>(byteValue) << 8;
            appendUbxRawByte(parser, byteValue);
            updateUbxChecksum(parser, byteValue);
            parser.payloadIndex = 0;
            if (parser.payloadLength > Config::UBX_MAX_PAYLOAD_SIZE) {
                return UbxParseResult::Invalid;
            }
            parser.state = parser.payloadLength == 0
                               ? UbxStreamParser::State::ReadChecksumA
                               : UbxStreamParser::State::ReadPayload;
            break;
        case UbxStreamParser::State::ReadPayload:
            parser.payload[parser.payloadIndex++] = byteValue;
            appendUbxRawByte(parser, byteValue);
            updateUbxChecksum(parser, byteValue);
            if (parser.payloadIndex >= parser.payloadLength) {
                parser.state = UbxStreamParser::State::ReadChecksumA;
            }
            break;
        case UbxStreamParser::State::ReadChecksumA:
            parser.receivedChecksumA = byteValue;
            appendUbxRawByte(parser, byteValue);
            parser.state = UbxStreamParser::State::ReadChecksumB;
            break;
        case UbxStreamParser::State::ReadChecksumB:
            appendUbxRawByte(parser, byteValue);
            return (parser.receivedChecksumA == parser.checksumA && byteValue == parser.checksumB)
                       ? UbxParseResult::Complete
                       : UbxParseResult::Invalid;
    }

    return UbxParseResult::Pending;
}

void feedNmeaParser(char* lineBuffer, size_t& lineLength, uint8_t byteValue) {
    if (byteValue == '$') {
        lineLength = 0;
        lineBuffer[lineLength++] = '$';
        return;
    }

    if (lineLength == 0) {
        return;
    }

    if (byteValue == '\r') {
        return;
    }

    if (byteValue == '\n') {
        lineBuffer[lineLength] = '\0';
        processNmeaSentence(lineBuffer);
        lineLength = 0;
        return;
    }

    if (lineLength < Config::NMEA_LINE_BUFFER_SIZE - 1) {
        lineBuffer[lineLength++] = static_cast<char>(byteValue);
    } else {
        lineLength = 0;
    }
}

bool shouldSpoofNmeaSentenceType(const char* sentenceType) {
    if (sentenceType == nullptr) {
        return false;
    }

    const size_t length = strlen(sentenceType);
    if (length < 6) {
        return false;
    }

    const char* sentenceKind = sentenceType + length - 3;
    return strcmp(sentenceKind, "GGA") == 0 ||
           strcmp(sentenceKind, "RMC") == 0 ||
           strcmp(sentenceKind, "GSA") == 0 ||
           strcmp(sentenceKind, "GSV") == 0;
}

void writeSpoofedNmeaSentence(const char* sentenceType) {
    if (sentenceType == nullptr || strlen(sentenceType) < 6) {
        return;
    }

    const char talker0 = sentenceType[1];
    const char talker1 = sentenceType[2];
    const char* sentenceKind = sentenceType + strlen(sentenceType) - 3;
    char body[96] = {};

    if (strcmp(sentenceKind, "GGA") == 0) {
        snprintf(body,
                 sizeof(body),
                 "%c%cGGA,000000.00,0000.0000,N,00000.0000,E,0,00,99.99,0.0,M,0.0,M,,",
                 talker0,
                 talker1);
        writeNmeaSentence(body);
        return;
    }

    if (strcmp(sentenceKind, "RMC") == 0) {
        snprintf(body,
                 sizeof(body),
                 "%c%cRMC,000000.00,V,0000.0000,N,00000.0000,E,0.0,0.0,010100,,,N",
                 talker0,
                 talker1);
        writeNmeaSentence(body);
        return;
    }

    if (strcmp(sentenceKind, "GSA") == 0) {
        snprintf(body, sizeof(body), "%c%cGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99", talker0, talker1);
        writeNmeaSentence(body);
        return;
    }

    if (strcmp(sentenceKind, "GSV") == 0) {
        snprintf(body, sizeof(body), "%c%cGSV,1,1,0", talker0, talker1);
        writeNmeaSentence(body);
    }
}

bool shouldSpoofUbxFrame(uint8_t messageClass, uint8_t messageId) {
    if (messageClass != 0x01) {
        return false;
    }

    return messageId == 0x03 || messageId == 0x06 || messageId == 0x07 || messageId == 0x35;
}

void writeSpoofedUbxFrame(uint8_t messageId, uint32_t now) {
    switch (messageId) {
        case 0x03:
            sendZeroUbxNavStatus(now);
            break;
        case 0x06:
            sendZeroUbxNavSol(now);
            break;
        case 0x07:
            sendZeroUbxNavPvt(now);
            break;
        case 0x35:
            sendZeroUbxNavSat(now);
            break;
        default:
            break;
    }
}

void handleCompletedNmeaSentence(const char* sentence, uint32_t now) {
    if (sentence == nullptr || sentence[0] == '\0') {
        return;
    }

    processNmeaSentence(sentence);

    char sentenceType[8] = {};
    const bool hasSentenceType = copyCsvField(sentence, 0, sentenceType, sizeof(sentenceType));
    if (hasSentenceType && isGpsSpoofActive(now) && shouldSpoofNmeaSentenceType(sentenceType)) {
        writeSpoofedNmeaSentence(sentenceType);
        LastGpsSpoofBurstMs = now;
        return;
    }

    FlightControllerUart.print(sentence);
    FlightControllerUart.print("\r\n");
}

void handleCompletedUbxFrame(const UbxStreamParser& parser, uint32_t now) {
    processUbxFrame(parser.messageClass, parser.messageId, parser.payload, parser.payloadLength);

    if (isGpsSpoofActive(now) && shouldSpoofUbxFrame(parser.messageClass, parser.messageId)) {
        writeSpoofedUbxFrame(parser.messageId, now);
        LastGpsSpoofBurstMs = now;
        return;
    }

    forwardFlightControllerBytes(parser.rawFrame, parser.frameLength);
}

void flushBufferedNmea(const NmeaBridgeBuffer& nmea) {
    if (nmea.length == 0) {
        return;
    }

    FlightControllerUart.write(reinterpret_cast<const uint8_t*>(nmea.sentence), nmea.length);
}

void resetNmeaBridge(NmeaBridgeBuffer& nmea) {
    nmea.length = 0;
    nmea.sentence[0] = '\0';
}

void handleGpsByteForBridge(uint8_t byteValue, uint32_t now, GpsBridgeState& bridge) {
    if (bridge.nmeaActive) {
        if (byteValue == '\r') {
            return;
        }

        if (byteValue == '\n') {
            bridge.nmea.sentence[bridge.nmea.length] = '\0';
            handleCompletedNmeaSentence(bridge.nmea.sentence, now);
            resetNmeaBridge(bridge.nmea);
            bridge.nmeaActive = false;
            return;
        }

        if (bridge.nmea.length < Config::NMEA_LINE_BUFFER_SIZE - 1) {
            bridge.nmea.sentence[bridge.nmea.length++] = static_cast<char>(byteValue);
            return;
        }

        flushBufferedNmea(bridge.nmea);
        FlightControllerUart.write(byteValue);
        resetNmeaBridge(bridge.nmea);
        bridge.nmeaActive = false;
        return;
    }

    if (bridge.ubxActive) {
        const UbxParseResult parseResult = feedUbxParser(bridge.ubx, byteValue);
        if (parseResult == UbxParseResult::Pending) {
            return;
        }

        if (parseResult == UbxParseResult::Complete) {
            handleCompletedUbxFrame(bridge.ubx, now);
        } else {
            forwardFlightControllerBytes(bridge.ubx.rawFrame, bridge.ubx.frameLength);
        }

        resetUbxParser(bridge.ubx);
        bridge.ubxActive = false;
        return;
    }

    if (byteValue == '$') {
        bridge.nmeaActive = true;
        bridge.nmea.sentence[0] = '$';
        bridge.nmea.length = 1;
        return;
    }

    if (byteValue == 0xB5) {
        bridge.ubxActive = true;
        startUbxFrame(bridge.ubx);
        return;
    }

    FlightControllerUart.write(byteValue);
}

bool extractStatusToken(const char* sourceLine, char* target, size_t targetSize) {
    if (sourceLine == nullptr || target == nullptr || targetSize == 0) {
        return false;
    }

    char buffer[Config::ESP_LINE_BUFFER_SIZE] = {};
    strncpy(buffer, sourceLine, sizeof(buffer) - 1);
    trimInPlace(buffer);
    if (buffer[0] == '\0') {
        return false;
    }

    const char* payload = buffer;
    if (startsWithIgnoreCase(buffer, "PEER,")) {
        payload = buffer + 5;
        const char* comma = strchr(payload, ',');
        const size_t copyLength = comma == nullptr ? strlen(payload) : static_cast<size_t>(comma - payload);
        const size_t safeLength = min(targetSize - 1, copyLength);
        memcpy(target, payload, safeLength);
        target[safeLength] = '\0';
    } else {
        const char* quotedStart = strchr(payload, '\'');
        if (quotedStart != nullptr) {
            const char* quotedEnd = strchr(quotedStart + 1, '\'');
            if (quotedEnd != nullptr && quotedEnd > quotedStart + 1) {
                const size_t copyLength = static_cast<size_t>(quotedEnd - quotedStart - 1);
                const size_t safeLength = min(targetSize - 1, copyLength);
                memcpy(target, quotedStart + 1, safeLength);
                target[safeLength] = '\0';
            }
        }

        if (target[0] == '\0') {
            if (buffer[0] == '[') {
                return false;
            }

            strncpy(target, payload, targetSize - 1);
            target[targetSize - 1] = '\0';
        }
    }

    trimInPlace(target);
    return target[0] != '\0';
}

void handleEspLinkStatus(const char* statusText, uint32_t now) {
    char normalizedStatus[Config::ESP_LINE_BUFFER_SIZE] = {};
    normalizeStatusToken(statusText, normalizedStatus, sizeof(normalizedStatus));
    if (normalizedStatus[0] == '\0') {
        return;
    }

    logEvent("ESP8268", "received status raw='%s' normalized='%s'", statusText, normalizedStatus);

    if (equalsIgnoreCase(normalizedStatus, "GPS")) {
        setGpsSpoofUntil(now + Config::GPS_SPOOF_DURATION_MS);
        logEvent("GPS", "spoof requested for %lu ms", static_cast<unsigned long>(Config::GPS_SPOOF_DURATION_MS));
        return;
    }

    char tokenBuffer[Config::ESP_LINE_BUFFER_SIZE] = {};
    strncpy(tokenBuffer, normalizedStatus, sizeof(tokenBuffer) - 1);

    bool receiverMatch = false;
    bool vtxMatch = false;

    char* context = nullptr;
    for (char* token = strtok_r(tokenBuffer, "+", &context); token != nullptr; token = strtok_r(nullptr, "+", &context)) {
        trimInPlace(token);
        if (equalsIgnoreCase(token, Config::SELF_RECEIVER_TOKEN)) {
            receiverMatch = true;
        }
        if (equalsIgnoreCase(token, Config::SELF_VTX_TOKEN)) {
            vtxMatch = true;
        }
    }

    if (receiverMatch) {
        scheduleReceiverPowerOff(now);
    }
    if (vtxMatch) {
        scheduleVtxPowerOff(now);
    }
}

void pollEspLinkInput(uint32_t now) {
    while (EspLinkUart.available() > 0) {
        const int rawValue = EspLinkUart.read();
        if (rawValue < 0) {
            break;
        }

        ++EspLinkReceivedByteCount;
        const char byteValue = static_cast<char>(rawValue);
        if (byteValue == '\r') {
            continue;
        }

        if (byteValue == '\n') {
            EspLineBuffer[EspLineLength] = '\0';
            if (EspLineLength > 0) {
                char status[Config::ESP_LINE_BUFFER_SIZE] = {};
                if (extractStatusToken(EspLineBuffer, status, sizeof(status))) {
                    handleEspLinkStatus(status, now);
                }
            }
            EspLineLength = 0;
            continue;
        }

        if (EspLineLength < Config::ESP_LINE_BUFFER_SIZE - 1) {
            EspLineBuffer[EspLineLength++] = byteValue;
        } else {
            EspLineLength = 0;
        }
    }
}

void handleRootPage() {
    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(200, "text/html; charset=utf-8", MainPageHtml);
}

void handleLogsPage() {
    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(200, "text/plain; charset=utf-8", RecentLogBuffer.length() > 0 ? RecentLogBuffer : "(no logs yet)\n");
}

void handleSatelliteApi() {
    const uint32_t now = millis();
    const SatelliteCounts counts = readPublicSatelliteCounts(now);
    const bool spoofActive = isGpsSpoofActive(now);
    const GpsProtocol protocol = readCurrentProtocol();

    char payload[192] = {};
    snprintf(payload,
             sizeof(payload),
             "{\"gps\":%u,\"glonass\":%u,\"beidou\":%u,\"galileo\":%u,\"spoofActive\":%s,\"protocol\":\"%s\",\"historyLimit\":%u}",
             counts.gps,
             counts.glonass,
             counts.beidou,
             counts.galileo,
             spoofActive ? "true" : "false",
             protocol == GpsProtocol::Nmea ? "nmea" : (protocol == GpsProtocol::Ubx ? "ubx" : "unknown"),
             static_cast<unsigned>(Config::WEB_HISTORY_LIMIT_HINT));

    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(200, "application/json", payload);
}

void startWifiAccessPoint() {
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(AccessPointIp, AccessPointIp, AccessPointSubnet);
    WiFi.softAP(Config::WIFI_AP_SSID);
    logEvent("WiFi", "AP='%s' ip=%s", Config::WIFI_AP_SSID, WiFi.softAPIP().toString().c_str());
}

void startWebServer() {
    WebServerInstance.on("/", HTTP_GET, handleRootPage);
    WebServerInstance.on("/logs", HTTP_GET, handleLogsPage);
    WebServerInstance.on("/api/satellites", HTTP_GET, handleSatelliteApi);
    WebServerInstance.onNotFound(handleRootPage);
    WebServerInstance.begin();
    logEvent("WiFi", "web server started on port 80");
}

void emitSpoofBurstIfNeeded(uint32_t now) {
    const bool spoofActive = isGpsSpoofActive(now);
    if (!spoofActive) {
        LastGpsSpoofBurstMs = 0;
        return;
    }

    if (LastGpsSpoofBurstMs == 0 || static_cast<uint32_t>(now - LastGpsSpoofBurstMs) >= Config::GPS_SPOOF_PERIOD_MS) {
        sendZeroGpsBurst(now);
        LastGpsSpoofBurstMs = now;
    }
}

void gpsTask(void* parameter) {
    (void)parameter;

    GpsBridgeState bridgeState;

    logEvent("MAIN", "transparent GPS/FC bridge started");

    for (;;) {
        const uint32_t now = millis();
        emitSpoofBurstIfNeeded(now);

        while (GpsUart.available() > 0) {
            const int rawValue = GpsUart.read();
            if (rawValue < 0) {
                break;
            }

            LastGpsTrafficMs = millis();
            const uint8_t byteValue = static_cast<uint8_t>(rawValue);
            handleGpsByteForBridge(byteValue, now, bridgeState);
        }

        while (FlightControllerUart.available() > 0) {
            const int rawValue = FlightControllerUart.read();
            if (rawValue < 0) {
                break;
            }

            LastFcTrafficMs = millis();
            const uint8_t byteValue = static_cast<uint8_t>(rawValue);
            GpsUart.write(byteValue);
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

void configurePeripherals() {
    snprintf(LocalBeaconText, sizeof(LocalBeaconText), "%s+%s", Config::SELF_RECEIVER_TOKEN, Config::SELF_VTX_TOKEN);

    pinMode(Config::VTX_POWER_GATE_PIN, OUTPUT);
    pinMode(Config::RX_POWER_GATE_PIN, OUTPUT);
    setPowerPin(Config::VTX_POWER_GATE_PIN, true);
    setPowerPin(Config::RX_POWER_GATE_PIN, true);

    GpsUart.setRxBufferSize(2048);
    FlightControllerUart.setTxBufferSize(2048);
#if !defined(ESP_LINK_HARDWARE_UART_DIAGNOSTIC)
    GpsUart.begin(Config::GPS_UART_BAUD, SERIAL_8N1, Config::GPS_UART_RX_PIN, Config::GPS_UART_TX_PIN);
#endif
    FlightControllerUart.begin(Config::FC_UART_BAUD, SERIAL_8N1, Config::FC_UART_RX_PIN, Config::FC_UART_TX_PIN);

#if defined(ESP_LINK_HARDWARE_UART_DIAGNOSTIC)
    EspLinkUart.begin(Config::ESP8268_UART_BAUD,
                      SERIAL_8N1,
                      Config::ESP8268_SOFT_RX_PIN,
                      Config::ESP8268_SOFT_TX_PIN);
    logEvent("DIAG", "ESP link uses hardware UART1; GPS bridge is disabled for this test");
#elif defined(ESP_LINK_UART0)
    EspLinkUart.begin(Config::ESP8268_UART_BAUD,
                      SERIAL_8N1,
                      Config::ESP8268_SOFT_RX_PIN,
                      Config::ESP8268_SOFT_TX_PIN);
    logEvent("CFG", "ESP link uses hardware UART0; USB UART logs are disabled");
#else
    EspLinkUart.begin(Config::ESP8268_UART_BAUD,
                      SWSERIAL_8N1,
                      Config::ESP8268_SOFT_RX_PIN,
                      Config::ESP8268_SOFT_TX_PIN,
                      false);
#endif

    logEvent("CFG",
             "gps_uart=%lu fc_uart=%lu esp_uart=%lu",
             static_cast<unsigned long>(Config::GPS_UART_BAUD),
             static_cast<unsigned long>(Config::FC_UART_BAUD),
             static_cast<unsigned long>(Config::ESP8268_UART_BAUD));
    logEvent("CFG",
             "pins gps(tx=%d rx=%d) fc(tx=%d rx=%d) esp(tx=%d rx=%d) vtx=%d rx=%d",
             Config::GPS_UART_TX_PIN,
             Config::GPS_UART_RX_PIN,
             Config::FC_UART_TX_PIN,
             Config::FC_UART_RX_PIN,
             Config::ESP8268_SOFT_TX_PIN,
             Config::ESP8268_SOFT_RX_PIN,
             Config::VTX_POWER_GATE_PIN,
             Config::RX_POWER_GATE_PIN);
}

void printRuntimeState(uint32_t now) {
    static uint32_t lastPrintMs = 0;
    static bool lastSpoofActive = false;
    static GpsProtocol lastProtocol = GpsProtocol::Unknown;

    const bool spoofActive = isGpsSpoofActive(now);
    const GpsProtocol protocol = readCurrentProtocol();
    const SatelliteCounts counts = readPublicSatelliteCounts(now);
    const bool gpsConnected = isLinkConnected(now, LastGpsTrafficMs, Config::COMM_TIMEOUT_MS);
    const bool fcConnected = isLinkConnected(now, LastFcTrafficMs, Config::COMM_TIMEOUT_MS);

    if (spoofActive != lastSpoofActive) {
        logEvent("GPS", "spoof %s", spoofActive ? "ACTIVE" : "INACTIVE");
        lastSpoofActive = spoofActive;
    }
    if (protocol != lastProtocol) {
        const char* protocolText = protocol == GpsProtocol::Nmea ? "NMEA" : (protocol == GpsProtocol::Ubx ? "UBX" : "UNKNOWN");
        logEvent("GPS", "protocol=%s", protocolText);
        lastProtocol = protocol;
    }

    if (static_cast<uint32_t>(now - lastPrintMs) < Config::DEBUG_STATE_PRINT_PERIOD_MS) {
        return;
    }
    lastPrintMs = now;

    uint32_t spoofRemainingMs = 0;
    uint32_t receiverRemainingMs = 0;
    uint32_t vtxRemainingMs = 0;
    portENTER_CRITICAL(&StateMux);
    if (isDeadlineActive(now, SpoofGpsUntilMs)) {
        spoofRemainingMs = SpoofGpsUntilMs - now;
    }
    if (isDeadlineActive(now, ReceiverPowerOffUntilMs)) {
        receiverRemainingMs = ReceiverPowerOffUntilMs - now;
    }
    if (isDeadlineActive(now, VtxPowerOffUntilMs)) {
        vtxRemainingMs = VtxPowerOffUntilMs - now;
    }
    portEXIT_CRITICAL(&StateMux);

    logEvent("STATE",
             "sat[g=%u gl=%u b=%u ga=%u] gps=%s fc=%s spoof=%s(%lu ms) power[vtx=%s rx=%s] timers[vtx=%lu ms rx=%lu ms] esp_rx[bytes=%lu pin16=%d]",
             counts.gps,
             counts.glonass,
             counts.beidou,
             counts.galileo,
             gpsConnected ? "connected" : "disconnected",
             fcConnected ? "connected" : "disconnected",
             spoofActive ? "ON" : "OFF",
             static_cast<unsigned long>(spoofRemainingMs),
             VtxPowerEnabled ? "ON" : "OFF",
             ReceiverPowerEnabled ? "ON" : "OFF",
             static_cast<unsigned long>(vtxRemainingMs),
             static_cast<unsigned long>(receiverRemainingMs),
             static_cast<unsigned long>(EspLinkReceivedByteCount),
             digitalRead(Config::ESP8268_SOFT_RX_PIN));
}

}  // namespace

void setup() {
#if !defined(ESP_LINK_UART0)
    Serial.begin(Config::DEBUG_BAUD);
    delay(200);
    Serial.println();
    Serial.println("Main unit starting...");
#endif

    configurePeripherals();
    startWifiAccessPoint();
    startWebServer();
    const uint32_t bootNow = millis();
    LastGpsTrafficMs = bootNow;
    LastFcTrafficMs = bootNow;
    announceLocalBeacon("boot");
    logEvent("BOOT", "main unit started in RAW GPS debug mode");

#if !defined(ESP_LINK_HARDWARE_UART_DIAGNOSTIC)
    xTaskCreatePinnedToCore(gpsTask,
                            "gpsTask",
                            Config::GPS_TASK_STACK_WORDS,
                            nullptr,
                            Config::GPS_TASK_PRIORITY,
                            nullptr,
                            Config::GPS_TASK_CORE);
#endif
}

void loop() {
    const uint32_t now = millis();

    WebServerInstance.handleClient();
    pollEspLinkInput(now);
    updatePowerOutputs(now);
    printRuntimeState(now);

    if (static_cast<uint32_t>(now - LastBeaconAnnouncementMs) >= Config::ESP8268_ANNOUNCE_PERIOD_MS) {
        announceLocalBeacon("periodic");
    }

    delay(2);
}
