# SuperBeacon — LoRa-система статуса для FPV дронов

Открытый (без шифрования) двусторонний LoRa-линк между наземной станцией и
дроном. Земля передаёт команды/статусы (`GPS`, `400`, `5800`, `400+5800`, ...),
борт подтверждает свой режим ответным маяком и выполняет действия
(GPS spoof, отключение питания приёмника/VTX).

## Структура проекта

```
SuperBeacon/
├── Beren/                  ← прошивка GroundControl (наземная станция)
│   ├── src/main.cpp           общий исходник маяка (роль задаётся флагом сборки)
│   ├── include/config.h       частоты, пины, параметры LoRa
│   └── platformio.ini         сборка ROLE_A (по умолчанию)
│
├── Drone/                  ← прошивки бортовой части
│   ├── DroneControl/          LoRa-маяк борта (ESP8285 + SX1278, ROLE_B)
│   └── MainUnit/              главный модуль (ESP32-S3): GPS-мост, управление
│                              питанием VTX/приёмника, Wi-Fi мониторинг
│
├── Include/                ← документация и вспомогательные файлы
│   ├── docs/                  вся документация (см. ниже)
│   ├── tools/                 uart_test.py, reset_to_bootloader.py, *.ps1
│   ├── PCB photos/            фото платы приёмной части
│   ├── TX photos PCB/         фото платы TX-модуля
│   ├── wifi_screenshots/      скриншоты веб-страницы MainUnit
│   └── files_from_firmware/   дамп заводской прошивки ELRS (бэкап)
│
└── README.md               ← этот файл
```

## Как это работает

| Узел | Железо | Роль |
|------|--------|------|
| **Beren (GroundControl)** | ESP8285 + SX1278 | Принимает команду по UART, шлёт её в эфир на **450.000 МГц** (4 раза/с, префикс `G`); слушает ответ борта на 455.000 МГц и отдаёт его в UART |
| **Drone/DroneControl** | ESP8285 + SX1278 | Слушает 450.000 МГц, передаёт команду в MainUnit по UART; свой режим непрерывно шлёт обратно на **455.000 МГц** |
| **Drone/MainUnit** | ESP32-S3 | Мост GPS ⇄ полётный контроллер; по командам делает GPS spoof (30 с), отключает питание приёмника (20 с) или VTX (30 с); Wi-Fi точка `GPS Tester` с веб-страницей `http://192.168.1.1/` |

Ключевые параметры (частоты 450/455 МГц, SF10, 17 дБм, UART 4800) — в
`include/config.h` каждой прошивки. Диапазон SX1278 — 410–525 МГц.
Пакеты не шифруются, единственная защита от шума — магический префикс `SB`.

⚠️ **Beren и Drone/DroneControl собираются из одного исходника**, но роль
зашита в `include/config.h` каждой папки: Beren — всегда `ROLE_A`,
Drone/DroneControl — всегда `ROLE_B` (сборка с чужой ролью даёт ошибку
компиляции). Изменения логики вносите в обе копии.

## Быстрый старт

```bash
# Наземная станция
cd Beren && pio run -t upload

# Маяк борта
cd Drone/DroneControl && pio run -t upload

# Главный модуль борта
cd Drone/MainUnit && pio run -t upload

# Тест UART с компьютера
python Include/tools/uart_test.py COM6
```

## Документация (Include/docs/)

| Файл | Назначение |
|------|-----------|
| [START_HERE.md](Include/docs/START_HERE.md) | С чего начать новичку |
| [INDEX.md](Include/docs/INDEX.md) | Навигация по проекту |
| [FIRMWARE_TECHNICAL.md](Include/docs/FIRMWARE_TECHNICAL.md) | Техническое описание маяка: протокол, частоты, пины |
| [QUICKSTART.md](Include/docs/QUICKSTART.md) | Пошаговый чек-лист запуска |
| [CHEATSHEET.md](Include/docs/CHEATSHEET.md) | Быстрая шпаргалка команд |
| [PINOUT_CHECK.md](Include/docs/PINOUT_CHECK.md) | Проверка распиновки SX1278 (обязательно перед прошивкой!) |
| [UPLOAD_TROUBLESHOOTING.md](Include/docs/UPLOAD_TROUBLESHOOTING.md) | Если прошивка не загружается |
| [STATUS_AND_NEXT_STEPS.md](Include/docs/STATUS_AND_NEXT_STEPS.md) | Статус проекта и следующие шаги |
| [FILES_REFERENCE.md](Include/docs/FILES_REFERENCE.md) | Справка по файлам |
| [PROJECT_COMPLETE.md](Include/docs/PROJECT_COMPLETE.md), [FINAL_CHECKLIST.md](Include/docs/FINAL_CHECKLIST.md), [FIRMWARE_UPLOAD_STATUS.md](Include/docs/FIRMWARE_UPLOAD_STATUS.md) | Итоги и чек-листы |

⚠️ Пути внутри старых документов могут ссылаться на прежнюю структуру
(`firmware/`, `Main unit/`) — актуальная структура описана здесь.

## Типичные проблемы

| Проблема | Решение |
|----------|---------|
| `Radio init failed` в консоли | Неверные пины SX1278 — см. [PINOUT_CHECK.md](Include/docs/PINOUT_CHECK.md) |
| Не загружается на плату | [UPLOAD_TROUBLESHOOTING.md](Include/docs/UPLOAD_TROUBLESHOOTING.md), `Include/tools/reset_to_bootloader.py` |
| Устройства не слышат друг друга | Проверьте: одно ROLE_A, второе ROLE_B, одинаковые настройки LoRa |
