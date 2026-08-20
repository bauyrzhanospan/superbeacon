#include <Arduino.h>
#include <Preferences.h>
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

// GPS receive-only assembly state (NMEA line + UBX frame reassembly). MainUnit
// only listens to the GPS now, so nothing is forwarded on completion.
struct GpsReceiveState {
    bool nmeaActive = false;
    bool ubxActive = false;
    NmeaBridgeBuffer nmea;
    UbxStreamParser ubx;
};

// UART controller assignment on this board:
//   UART0 (GPIO43/44) -> USB console / logs via the onboard CH343 bridge
//   UART1 (GPIO15/16) -> DroneControl ESP link (LoRa beacon)
//   UART2 (GPIO5 RX)  -> GPS, receive only
HardwareSerial GpsUart(2);
HardwareSerial EspLinkUart(1);
WebServer WebServerInstance(80);

portMUX_TYPE StateMux = portMUX_INITIALIZER_UNLOCKED;

SatelliteCounts RealSatelliteCounts;
// Last time (millis) each constellation's count was refreshed by a GSV/NAV-SAT.
// Used to expire stale counts so the UI drops when satellites fall out of view.
uint32_t SatGpsSeenMs = 0;
uint32_t SatGlonassSeenMs = 0;
uint32_t SatBeidouSeenMs = 0;
uint32_t SatGalileoSeenMs = 0;
// The GPS may emit NMEA and UBX simultaneously; each reports a different metric
// (NMEA GSV = satellites in view, UBX NAV-SAT = all tracked). Counting both into
// one store makes them overwrite each other and flicker to 0. Lock onto the
// first protocol that delivers a satellite update and ignore the other.
GpsProtocol SatCountSource = GpsProtocol::Unknown;
GpsProtocol CurrentGpsProtocol = GpsProtocol::Unknown;

// Power-gate OFF deadlines (0 = powered on). A gate is OFF while now < deadline.
uint32_t GpsPowerOffUntilMs = 0;
uint32_t ReceiverPowerOffUntilMs = 0;
uint32_t Vtx1PowerOffUntilMs = 0;
uint32_t Vtx2PowerOffUntilMs = 0;

bool GpsPowerEnabled = true;
bool ReceiverPowerEnabled = true;
bool Vtx1PowerEnabled = true;
bool Vtx2PowerEnabled = true;

uint32_t LastBeaconAnnouncementMs = 0;
uint32_t BeaconAnnouncementCounter = 0;
uint32_t EspLinkReceivedByteCount = 0;
uint32_t LastGpsTrafficMs = 0;
char LocalBeaconText[Config::LOCAL_BEACON_BUFFER_SIZE] = {};
char EspLineBuffer[Config::ESP_LINE_BUFFER_SIZE] = {};
size_t EspLineLength = 0;
String RecentLogBuffer;

Preferences SettingsStorage;
uint16_t ControlFrequencyMhz = Config::DEFAULT_CONTROL_FREQ_MHZ;
char ControlFrequencyToken[8] = {};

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
    button { background: #2563eb; color: white; border: none; border-radius: 8px; padding: 10px 14px; cursor: pointer; }
    .list { display: flex; flex-direction: column; gap: 12px; }
    pre { margin: 0; background: #030712; border: 1px solid #374151; border-radius: 12px; padding: 12px; white-space: pre-wrap; }
    .hint { color: #9ca3af; font-size: 13px; }
  </style>
</head>
<body>
  <h1>GPS Tester</h1>
  <div class="toolbar">
    <div class="hint">История хранится в браузере. Новая запись добавляется каждые 2 секунды.</div>
    <button id="clear-history" type="button">Очистить историю</button>
    <a href="/settings" style="color:#93c5fd;">Настройки</a>
  </div>
  <div id="history" class="list"></div>

  <script>
    const STORAGE_KEY = 'gps-tester-history-v1';
    const HISTORY_LIMIT = 200;
    const historyRoot = document.getElementById('history');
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

const char SettingsPageHtml[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="ru">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Настройки частот</title>
  <style>
    body { font-family: Arial, sans-serif; background: #111827; color: #f9fafb; margin: 0; padding: 16px; }
    h1 { margin-top: 0; font-size: 24px; }
    .card { background: #1f2937; border-radius: 12px; padding: 16px; margin-bottom: 16px; max-width: 480px; }
    .card h2 { margin: 0 0 12px; font-size: 18px; }
    .options { display: flex; gap: 12px; flex-wrap: wrap; }
    .options label { display: flex; align-items: center; gap: 6px; background: #030712; border: 1px solid #374151; border-radius: 8px; padding: 10px 14px; cursor: pointer; }
    .options input:checked + span { color: #60a5fa; font-weight: bold; }
    button { background: #2563eb; color: white; border: none; border-radius: 8px; padding: 10px 14px; cursor: pointer; font-size: 16px; }
    button:disabled { background: #374151; cursor: wait; }
    .hint { color: #9ca3af; font-size: 13px; margin-top: 8px; }
    #save-status { margin-left: 12px; }
    #save-status.ok { color: #34d399; }
    #save-status.error { color: #f87171; }
    a { color: #93c5fd; }
  </style>
</head>
<body>
  <h1>Настройки частот</h1>
  <div class="card">
    <h2>Частота управления, МГц</h2>
    <div id="control-options" class="options">Загрузка...</div>
  </div>
  <div class="card">
    <h2>Видеоканалы</h2>
    <div class="hint">Видеолинки всегда включены: VTX1 = 1200 МГц, VTX2 = 2400+5800 МГц. В эфир передаётся <code id="beacon-preview">X+1200+2400+5800</code>.</div>
  </div>
  <div class="card">
    <button id="save" type="button">Сохранить</button>
    <span id="save-status"></span>
    <div class="hint">Настройки сохраняются в энергонезависимой памяти MainUnit и применяются сразу.</div>
  </div>
  <p><a href="/">← На главную</a></p>

  <script>
    const controlRoot = document.getElementById('control-options');
    const beaconPreview = document.getElementById('beacon-preview');
    const saveButton = document.getElementById('save');
    const saveStatus = document.getElementById('save-status');

    function renderOptions(root, name, options, selected) {
      root.innerHTML = options.map((value) => {
        const checked = value === selected ? ' checked' : '';
        return `<label><input type="radio" name="${name}" value="${value}"${checked}><span>${value}</span></label>`;
      }).join('');
    }

    function selectedValue(name) {
      const input = document.querySelector(`input[name="${name}"]:checked`);
      return input ? input.value : null;
    }

    function updateBeaconPreview() {
      const control = selectedValue('control');
      beaconPreview.textContent = (control || 'X') + '+1200+2400+5800';
    }

    async function load() {
      const response = await fetch('/api/settings', { cache: 'no-store' });
      if (!response.ok) {
        throw new Error('HTTP ' + response.status);
      }
      const data = await response.json();
      renderOptions(controlRoot, 'control', data.controlOptions, data.control);
      controlRoot.addEventListener('change', updateBeaconPreview);
      updateBeaconPreview();
    }

    async function save() {
      const control = selectedValue('control');
      if (!control) {
        return;
      }

      saveButton.disabled = true;
      saveStatus.textContent = '';
      try {
        const body = 'control=' + encodeURIComponent(control);
        const response = await fetch('/api/settings', {
          method: 'POST',
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
          body
        });
        if (!response.ok) {
          throw new Error('HTTP ' + response.status);
        }
        saveStatus.textContent = 'Сохранено';
        saveStatus.className = 'ok';
      } catch (error) {
        console.error('Save failed', error);
        saveStatus.textContent = 'Ошибка сохранения';
        saveStatus.className = 'error';
      } finally {
        saveButton.disabled = false;
      }
    }

    saveButton.addEventListener('click', save);
    load().catch((error) => {
      console.error('Load failed', error);
      controlRoot.textContent = 'Ошибка загрузки';
    });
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

// When the GPS power gate is off we report 0 satellites everywhere in the UI.
SatelliteCounts readPublicSatelliteCounts(uint32_t now) {
    portENTER_CRITICAL(&StateMux);
    const bool gpsOff = isDeadlineActive(now, GpsPowerOffUntilMs);
    SatelliteCounts counts = RealSatelliteCounts;
    const uint32_t gpsSeen = SatGpsSeenMs;
    const uint32_t glonassSeen = SatGlonassSeenMs;
    const uint32_t beidouSeen = SatBeidouSeenMs;
    const uint32_t galileoSeen = SatGalileoSeenMs;
    portEXIT_CRITICAL(&StateMux);

    if (gpsOff) {
        return SatelliteCounts{};
    }

    // Expire any constellation whose count has not been refreshed recently, so a
    // shrinking sky (or a whole constellation dropping out) is reflected instead
    // of latching the last higher value. Unsigned subtraction handles wrap.
    const uint32_t window = Config::GPS_SATELLITE_STALE_MS;
    if (static_cast<uint32_t>(now - gpsSeen) > window) {
        counts.gps = 0;
    }
    if (static_cast<uint32_t>(now - glonassSeen) > window) {
        counts.glonass = 0;
    }
    if (static_cast<uint32_t>(now - beidouSeen) > window) {
        counts.beidou = 0;
    }
    if (static_cast<uint32_t>(now - galileoSeen) > window) {
        counts.galileo = 0;
    }
    return counts;
}

bool isGpsPoweredOff(uint32_t now) {
    portENTER_CRITICAL(&StateMux);
    const bool active = isDeadlineActive(now, GpsPowerOffUntilMs);
    portEXIT_CRITICAL(&StateMux);
    return active;
}

void updateConstellationCount(char constellation, uint8_t count) {
    const uint32_t now = millis();
    portENTER_CRITICAL(&StateMux);
    switch (constellation) {
        case 'P':
            RealSatelliteCounts.gps = count;
            SatGpsSeenMs = now;
            break;
        case 'L':
            RealSatelliteCounts.glonass = count;
            SatGlonassSeenMs = now;
            break;
        case 'B':
            RealSatelliteCounts.beidou = count;
            SatBeidouSeenMs = now;
            break;
        case 'A':
            RealSatelliteCounts.galileo = count;
            SatGalileoSeenMs = now;
            break;
        default:
            break;
    }
    portEXIT_CRITICAL(&StateMux);
}

void updateCountsFromNavSat(const SatelliteCounts& counts) {
    const uint32_t now = millis();
    portENTER_CRITICAL(&StateMux);
    RealSatelliteCounts = counts;
    // NAV-SAT is a full snapshot of every tracked constellation, so refresh all
    // freshness stamps at once.
    SatGpsSeenMs = now;
    SatGlonassSeenMs = now;
    SatBeidouSeenMs = now;
    SatGalileoSeenMs = now;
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
    // Serial is the native USB CDC console (independent of the UART0 ESP link),
    // so logs can be watched over USB without disturbing the DroneControl link.
    Serial.println(fullLine);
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

bool isAllowedFrequency(uint16_t value, const uint16_t* options, size_t optionCount) {
    for (size_t index = 0; index < optionCount; ++index) {
        if (options[index] == value) {
            return true;
        }
    }
    return false;
}

// The transmitted beacon is always "X+1200+2400+5800" where X is the operator
// selected control channel. Only X changes; the two video channels are fixed.
void rebuildFrequencyTokens() {
    snprintf(ControlFrequencyToken, sizeof(ControlFrequencyToken), "%u", ControlFrequencyMhz);
    snprintf(LocalBeaconText, sizeof(LocalBeaconText), "%u+%s", ControlFrequencyMhz, Config::FIXED_VIDEO_TOKENS);
}

void loadRadioSettings() {
    SettingsStorage.begin(Config::SETTINGS_NVS_NAMESPACE, false);

    uint16_t control = SettingsStorage.getUShort(Config::SETTINGS_KEY_CONTROL_FREQ, Config::DEFAULT_CONTROL_FREQ_MHZ);

    if (!isAllowedFrequency(control,
                            Config::CONTROL_FREQ_OPTIONS_MHZ,
                            sizeof(Config::CONTROL_FREQ_OPTIONS_MHZ) / sizeof(Config::CONTROL_FREQ_OPTIONS_MHZ[0]))) {
        control = Config::DEFAULT_CONTROL_FREQ_MHZ;
    }

    ControlFrequencyMhz = control;
    rebuildFrequencyTokens();
    logEvent("SETTINGS", "loaded control=%u MHz beacon='%s'", ControlFrequencyMhz, LocalBeaconText);
}

void saveRadioSettings() {
    SettingsStorage.putUShort(Config::SETTINGS_KEY_CONTROL_FREQ, ControlFrequencyMhz);
    logEvent("SETTINGS", "saved control=%u MHz", ControlFrequencyMhz);
}

void scheduleGpsPowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::GPS_POWER_OFF_MS;
    if (!isLater(GpsPowerOffUntilMs, candidate)) {
        GpsPowerOffUntilMs = candidate;
    }
    logEvent("POWER", "gps OFF timer started for %lu ms", static_cast<unsigned long>(Config::GPS_POWER_OFF_MS));
}

void scheduleReceiverPowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::RECEIVER_POWER_OFF_MS;
    if (!isLater(ReceiverPowerOffUntilMs, candidate)) {
        ReceiverPowerOffUntilMs = candidate;
    }
    logEvent("POWER", "receiver OFF timer started for %lu ms", static_cast<unsigned long>(Config::RECEIVER_POWER_OFF_MS));
}

void scheduleVtx1PowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::VTX_POWER_OFF_MS;
    if (!isLater(Vtx1PowerOffUntilMs, candidate)) {
        Vtx1PowerOffUntilMs = candidate;
    }
    logEvent("POWER", "vtx1 (1200) OFF timer started for %lu ms", static_cast<unsigned long>(Config::VTX_POWER_OFF_MS));
}

void scheduleVtx2PowerOff(uint32_t now) {
    const uint32_t candidate = now + Config::VTX_POWER_OFF_MS;
    if (!isLater(Vtx2PowerOffUntilMs, candidate)) {
        Vtx2PowerOffUntilMs = candidate;
    }
    logEvent("POWER", "vtx2 (2400+5800) OFF timer started for %lu ms", static_cast<unsigned long>(Config::VTX_POWER_OFF_MS));
}

void updatePowerOutputs(uint32_t now) {
    const bool gpsShouldBeOn = !isDeadlineActive(now, GpsPowerOffUntilMs);
    const bool receiverShouldBeOn = !isDeadlineActive(now, ReceiverPowerOffUntilMs);
    const bool vtx1ShouldBeOn = !isDeadlineActive(now, Vtx1PowerOffUntilMs);
    const bool vtx2ShouldBeOn = !isDeadlineActive(now, Vtx2PowerOffUntilMs);

    if (gpsShouldBeOn != GpsPowerEnabled) {
        GpsPowerEnabled = gpsShouldBeOn;
        setPowerPin(Config::GPS_POWER_GATE_PIN, GpsPowerEnabled);
        logEvent("POWER", "gps -> %s", GpsPowerEnabled ? "ON" : "OFF");
    }

    if (receiverShouldBeOn != ReceiverPowerEnabled) {
        ReceiverPowerEnabled = receiverShouldBeOn;
        setPowerPin(Config::RX_POWER_GATE_PIN, ReceiverPowerEnabled);
        logEvent("POWER", "receiver -> %s", ReceiverPowerEnabled ? "ON" : "OFF");
    }

    if (vtx1ShouldBeOn != Vtx1PowerEnabled) {
        Vtx1PowerEnabled = vtx1ShouldBeOn;
        setPowerPin(Config::VTX1_POWER_GATE_PIN, Vtx1PowerEnabled);
        logEvent("POWER", "vtx1 -> %s", Vtx1PowerEnabled ? "ON" : "OFF");
    }

    if (vtx2ShouldBeOn != Vtx2PowerEnabled) {
        Vtx2PowerEnabled = vtx2ShouldBeOn;
        setPowerPin(Config::VTX2_POWER_GATE_PIN, Vtx2PowerEnabled);
        logEvent("POWER", "vtx2 -> %s", Vtx2PowerEnabled ? "ON" : "OFF");
    }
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

    // Lock satellite counting to NMEA unless UBX already claimed it.
    if (SatCountSource == GpsProtocol::Ubx) {
        return;
    }
    SatCountSource = GpsProtocol::Nmea;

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

    // Lock satellite counting to UBX unless NMEA already claimed it.
    if (SatCountSource == GpsProtocol::Nmea) {
        return;
    }
    SatCountSource = GpsProtocol::Ubx;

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

void resetNmeaBridge(NmeaBridgeBuffer& nmea) {
    nmea.length = 0;
    nmea.sentence[0] = '\0';
}

// Receive-only GPS byte handler: reassembles NMEA sentences / UBX frames and
// updates the satellite counts. Nothing is forwarded — the flight controller
// gets the GPS stream directly on its own parallel tap.
void handleGpsByteForParsing(uint8_t byteValue, GpsReceiveState& gps) {
    if (gps.nmeaActive) {
        if (byteValue == '\r') {
            return;
        }

        if (byteValue == '\n') {
            gps.nmea.sentence[gps.nmea.length] = '\0';
            processNmeaSentence(gps.nmea.sentence);
            resetNmeaBridge(gps.nmea);
            gps.nmeaActive = false;
            return;
        }

        if (gps.nmea.length < Config::NMEA_LINE_BUFFER_SIZE - 1) {
            gps.nmea.sentence[gps.nmea.length++] = static_cast<char>(byteValue);
            return;
        }

        resetNmeaBridge(gps.nmea);
        gps.nmeaActive = false;
        return;
    }

    if (gps.ubxActive) {
        const UbxParseResult parseResult = feedUbxParser(gps.ubx, byteValue);
        if (parseResult == UbxParseResult::Pending) {
            return;
        }

        if (parseResult == UbxParseResult::Complete) {
            processUbxFrame(gps.ubx.messageClass, gps.ubx.messageId, gps.ubx.payload, gps.ubx.payloadLength);
        }

        resetUbxParser(gps.ubx);
        gps.ubxActive = false;
        return;
    }

    if (byteValue == '$') {
        gps.nmeaActive = true;
        gps.nmea.sentence[0] = '$';
        gps.nmea.length = 1;
        return;
    }

    if (byteValue == 0xB5) {
        gps.ubxActive = true;
        startUbxFrame(gps.ubx);
        return;
    }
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

// Match the received command against the gate rules:
//   "GPS"                -> cut GPS power (also forces 0 satellites in the UI)
//   control token (X)    -> cut the control receiver (RX)
//   "1200"               -> cut video channel 1 (VTX1)
//   both "2400" & "5800" -> cut video channel 2 (VTX2); either one alone does not
void handleEspLinkStatus(const char* statusText, uint32_t now) {
    char normalizedStatus[Config::ESP_LINE_BUFFER_SIZE] = {};
    normalizeStatusToken(statusText, normalizedStatus, sizeof(normalizedStatus));
    if (normalizedStatus[0] == '\0') {
        return;
    }

    logEvent("ESP8268", "received status raw='%s' normalized='%s'", statusText, normalizedStatus);

    char tokenBuffer[Config::ESP_LINE_BUFFER_SIZE] = {};
    strncpy(tokenBuffer, normalizedStatus, sizeof(tokenBuffer) - 1);

    bool hasGps = false;
    bool hasControl = false;
    bool has1200 = false;
    bool has2400 = false;
    bool has5800 = false;

    char* context = nullptr;
    for (char* token = strtok_r(tokenBuffer, "+", &context); token != nullptr; token = strtok_r(nullptr, "+", &context)) {
        trimInPlace(token);
        if (equalsIgnoreCase(token, "GPS")) {
            hasGps = true;
        }
        if (equalsIgnoreCase(token, ControlFrequencyToken)) {
            hasControl = true;
        }
        if (equalsIgnoreCase(token, "1200")) {
            has1200 = true;
        }
        if (equalsIgnoreCase(token, "2400")) {
            has2400 = true;
        }
        if (equalsIgnoreCase(token, "5800")) {
            has5800 = true;
        }
    }

    if (hasGps) {
        scheduleGpsPowerOff(now);
    }
    if (hasControl) {
        scheduleReceiverPowerOff(now);
    }
    if (has1200) {
        scheduleVtx1PowerOff(now);
    }
    if (has2400 && has5800) {
        scheduleVtx2PowerOff(now);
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

void handleSettingsPage() {
    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(200, "text/html; charset=utf-8", SettingsPageHtml);
}

void sendSettingsJson(int statusCode) {
    char payload[160] = {};
    snprintf(payload,
             sizeof(payload),
             "{\"control\":%u,\"controlOptions\":[%u,%u,%u]}",
             ControlFrequencyMhz,
             Config::CONTROL_FREQ_OPTIONS_MHZ[0],
             Config::CONTROL_FREQ_OPTIONS_MHZ[1],
             Config::CONTROL_FREQ_OPTIONS_MHZ[2]);

    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(statusCode, "application/json", payload);
}

void handleSettingsApiGet() {
    sendSettingsJson(200);
}

void handleSettingsApiPost() {
    const long control = WebServerInstance.arg("control").toInt();

    const bool controlValid =
        control > 0 &&
        isAllowedFrequency(static_cast<uint16_t>(control),
                           Config::CONTROL_FREQ_OPTIONS_MHZ,
                           sizeof(Config::CONTROL_FREQ_OPTIONS_MHZ) / sizeof(Config::CONTROL_FREQ_OPTIONS_MHZ[0]));

    if (!controlValid) {
        WebServerInstance.sendHeader("Cache-Control", "no-store");
        WebServerInstance.send(400, "application/json", "{\"error\":\"invalid frequency\"}");
        return;
    }

    ControlFrequencyMhz = static_cast<uint16_t>(control);
    saveRadioSettings();
    rebuildFrequencyTokens();
    announceLocalBeacon("settings");
    sendSettingsJson(200);
}

void handleLogsPage() {
    WebServerInstance.sendHeader("Cache-Control", "no-store");
    WebServerInstance.send(200, "text/plain; charset=utf-8", RecentLogBuffer.length() > 0 ? RecentLogBuffer : "(no logs yet)\n");
}

void handleSatelliteApi() {
    const uint32_t now = millis();
    const SatelliteCounts counts = readPublicSatelliteCounts(now);
    const GpsProtocol protocol = readCurrentProtocol();

    char payload[192] = {};
    snprintf(payload,
             sizeof(payload),
             "{\"gps\":%u,\"glonass\":%u,\"beidou\":%u,\"galileo\":%u,\"protocol\":\"%s\",\"historyLimit\":%u}",
             counts.gps,
             counts.glonass,
             counts.beidou,
             counts.galileo,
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
    WebServerInstance.on("/settings", HTTP_GET, handleSettingsPage);
    WebServerInstance.on("/api/settings", HTTP_GET, handleSettingsApiGet);
    WebServerInstance.on("/api/settings", HTTP_POST, handleSettingsApiPost);
    WebServerInstance.on("/logs", HTTP_GET, handleLogsPage);
    WebServerInstance.on("/api/satellites", HTTP_GET, handleSatelliteApi);
    WebServerInstance.onNotFound(handleRootPage);
    WebServerInstance.begin();
    logEvent("WiFi", "web server started on port 80");
}

void gpsTask(void* parameter) {
    (void)parameter;

    GpsReceiveState gpsState;

    logEvent("MAIN", "GPS receive-only parser started (parallel tap, no TX to GPS)");

    for (;;) {
        while (GpsUart.available() > 0) {
            const int rawValue = GpsUart.read();
            if (rawValue < 0) {
                break;
            }

            LastGpsTrafficMs = millis();
            handleGpsByteForParsing(static_cast<uint8_t>(rawValue), gpsState);
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

void configurePeripherals() {
    pinMode(Config::VTX1_POWER_GATE_PIN, OUTPUT);
    pinMode(Config::VTX2_POWER_GATE_PIN, OUTPUT);
    pinMode(Config::RX_POWER_GATE_PIN, OUTPUT);
    pinMode(Config::GPS_POWER_GATE_PIN, OUTPUT);
    setPowerPin(Config::VTX1_POWER_GATE_PIN, true);
    setPowerPin(Config::VTX2_POWER_GATE_PIN, true);
    setPowerPin(Config::RX_POWER_GATE_PIN, true);
    setPowerPin(Config::GPS_POWER_GATE_PIN, true);

    GpsUart.setRxBufferSize(2048);
    // GPS on UART2, RX-only: TX pin is left unassigned so MainUnit never drives
    // the GPS line (it is a parallel tap off the FC's GPS feed).
    GpsUart.begin(Config::GPS_UART_BAUD, SERIAL_8N1, Config::GPS_UART_RX_PIN, -1);

    // DroneControl ESP link on UART1. UART0 is left for the USB console, so the
    // logEvent() output stays visible over the CH343 bridge.
    EspLinkUart.begin(Config::ESP8268_UART_BAUD,
                      SERIAL_8N1,
                      Config::ESP8268_SOFT_RX_PIN,
                      Config::ESP8268_SOFT_TX_PIN);
    logEvent("CFG",
             "uarts: console=UART0(USB) esp=UART1(gpio%d/%d) gps=UART2(gpio%d rx)",
             Config::ESP8268_SOFT_TX_PIN,
             Config::ESP8268_SOFT_RX_PIN,
             Config::GPS_UART_RX_PIN);

    logEvent("CFG",
             "gps_uart=%lu esp_uart=%lu",
             static_cast<unsigned long>(Config::GPS_UART_BAUD),
             static_cast<unsigned long>(Config::ESP8268_UART_BAUD));
    logEvent("CFG",
             "pins gps_rx=%d esp(tx=%d rx=%d) gates[vtx1=%d vtx2=%d rx=%d gps=%d]",
             Config::GPS_UART_RX_PIN,
             Config::ESP8268_SOFT_TX_PIN,
             Config::ESP8268_SOFT_RX_PIN,
             Config::VTX1_POWER_GATE_PIN,
             Config::VTX2_POWER_GATE_PIN,
             Config::RX_POWER_GATE_PIN,
             Config::GPS_POWER_GATE_PIN);
}

void printRuntimeState(uint32_t now) {
    static uint32_t lastPrintMs = 0;
    static bool lastGpsOff = false;
    static GpsProtocol lastProtocol = GpsProtocol::Unknown;

    const bool gpsOff = isGpsPoweredOff(now);
    const GpsProtocol protocol = readCurrentProtocol();
    const SatelliteCounts counts = readPublicSatelliteCounts(now);
    const bool gpsConnected = isLinkConnected(now, LastGpsTrafficMs, Config::COMM_TIMEOUT_MS);

    if (gpsOff != lastGpsOff) {
        logEvent("GPS", "power %s", gpsOff ? "OFF" : "ON");
        lastGpsOff = gpsOff;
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

    uint32_t gpsRemainingMs = 0;
    uint32_t receiverRemainingMs = 0;
    uint32_t vtx1RemainingMs = 0;
    uint32_t vtx2RemainingMs = 0;
    portENTER_CRITICAL(&StateMux);
    if (isDeadlineActive(now, GpsPowerOffUntilMs)) {
        gpsRemainingMs = GpsPowerOffUntilMs - now;
    }
    if (isDeadlineActive(now, ReceiverPowerOffUntilMs)) {
        receiverRemainingMs = ReceiverPowerOffUntilMs - now;
    }
    if (isDeadlineActive(now, Vtx1PowerOffUntilMs)) {
        vtx1RemainingMs = Vtx1PowerOffUntilMs - now;
    }
    if (isDeadlineActive(now, Vtx2PowerOffUntilMs)) {
        vtx2RemainingMs = Vtx2PowerOffUntilMs - now;
    }
    portEXIT_CRITICAL(&StateMux);

    logEvent("STATE",
             "sat[g=%u gl=%u b=%u ga=%u] gps=%s power[gps=%s vtx1=%s vtx2=%s rx=%s] "
             "timers[gps=%lu vtx1=%lu vtx2=%lu rx=%lu ms] esp_rx[bytes=%lu]",
             counts.gps,
             counts.glonass,
             counts.beidou,
             counts.galileo,
             gpsConnected ? "connected" : "disconnected",
             GpsPowerEnabled ? "ON" : "OFF",
             Vtx1PowerEnabled ? "ON" : "OFF",
             Vtx2PowerEnabled ? "ON" : "OFF",
             ReceiverPowerEnabled ? "ON" : "OFF",
             static_cast<unsigned long>(gpsRemainingMs),
             static_cast<unsigned long>(vtx1RemainingMs),
             static_cast<unsigned long>(vtx2RemainingMs),
             static_cast<unsigned long>(receiverRemainingMs),
             static_cast<unsigned long>(EspLinkReceivedByteCount));
}

}  // namespace

void setup() {
    Serial.begin(Config::DEBUG_BAUD);
#if defined(ARDUINO_USB_CDC_ON_BOOT) && (ARDUINO_USB_CDC_ON_BOOT == 1)
    // Never block the firmware if no USB host is attached (this runs on a drone).
    Serial.setTxTimeoutMs(0);
#endif
    delay(200);
    Serial.println();
    Serial.println("Main unit starting...");

    loadRadioSettings();
    configurePeripherals();
    startWifiAccessPoint();
    startWebServer();
    const uint32_t bootNow = millis();
    LastGpsTrafficMs = bootNow;
    announceLocalBeacon("boot");
    logEvent("BOOT", "main unit started (GPS parallel tap, 4 power gates)");

    xTaskCreatePinnedToCore(gpsTask,
                            "gpsTask",
                            Config::GPS_TASK_STACK_WORDS,
                            nullptr,
                            Config::GPS_TASK_PRIORITY,
                            nullptr,
                            Config::GPS_TASK_CORE);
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
