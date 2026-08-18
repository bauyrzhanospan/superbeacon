# Beren — прошивка GroundControl (наземная станция)

Прошивка LoRa-маяка для **наземной** стороны линка (роль `ROLE_A` / GroundControl).

- **Железо**: плата класса ESP8285/ESP8266 + радиомодуль SX1278 (бывшая ELRS `TX_400MHZ`)
- **TX**: 450.000 МГц — принимает по UART команду (`GPS`, `400`, `5800`, `400+5800`, ...)
  и шлёт её в эфир 4 раза за секунду с префиксом `G`
- **RX**: 455.000 МГц — слушает ответный маяк дрона и пересылает его в UART

## Сборка и прошивка

```bash
pio run                # собрать (по умолчанию ROLE_A = GroundControl)
pio run -t upload      # прошить
pio device monitor -b 4800
```

Дополнительные окружения:
- `esp12e-role-a-debug` — с отладочным выводом
- `esp12e-role-tester` — режим SuperTester (слушает оба канала попеременно)

## Важно

Исходный код (`src/main.cpp`) общий с
[Drone/DroneControl](../Drone/DroneControl/) — но роль зашита в `include/config.h`
каждой папки: здесь всегда `ROLE_A` (GroundControl), попытка собрать с `ROLE_B`
даст ошибку компиляции. Если правите логику — правьте в
обеих папках одинаково.

Перед первой прошивкой проверьте распиновку SX1278 ⇄ ESP:
[Include/docs/PINOUT_CHECK.md](../Include/docs/PINOUT_CHECK.md).
Техническое описание протокола: [Include/docs/FIRMWARE_TECHNICAL.md](../Include/docs/FIRMWARE_TECHNICAL.md).
