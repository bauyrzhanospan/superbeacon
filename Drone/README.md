# Drone — прошивки бортовой части

Две прошивки, которые стоят на дроне:

## [DroneControl/](DroneControl/) — LoRa-маяк борта

Роль `ROLE_B`: плата ESP8285/ESP8266 + SX1278.

- **RX**: 450.000 МГц — слушает команды от GroundControl (Beren), снимает префикс `G`
  и отдаёт команду в UART (в MainUnit)
- **TX**: 455.000 МГц — после получения режима по UART непрерывно шлёт его обратно
  в эфир (до нового значения или `STOP`)

```bash
cd DroneControl
pio run                # по умолчанию ROLE_B = DroneControl
pio run -t upload
```

Исходник общий с [Beren](../Beren/), но роль зашита в `include/config.h`:
здесь всегда `ROLE_B` (DroneControl), сборка с `ROLE_A` даст ошибку компиляции.

## [MainUnit/](MainUnit/) — главный модуль борта (ESP32-S3)

Отдельный проект PlatformIO, «мозг» бортовой части:

- Прозрачный мост GPS ⇄ полётный контроллер (STM32F405)
- Связь с DroneControl (ESP8268) по SoftwareSerial: шлёт маяк `400+5800`,
  реагирует на входящие команды
- По команде `GPS` — 30 секунд подменяет навигационные пакеты «нулевыми спутниками» (GPS spoof)
- По совпадению частоты приёмника / видеоканала — временно отключает питание
  приёмника (20 с) или VTX (30 с)
- Wi-Fi точка `GPS Tester` с веб-страницей мониторинга на `http://192.168.1.1/`

```bash
cd MainUnit
pio run
```

Подробности: [MainUnit/README.md](MainUnit/README.md).
