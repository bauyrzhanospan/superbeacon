# 📡 SuperBeacon — Полная прошивка LoRa-маяка статуса для FPV

## 🚀 НАЧНИТЕ ОТСЮДА

Если вы только начали:

1. **[STATUS_AND_NEXT_STEPS.md](STATUS_AND_NEXT_STEPS.md)** ← 👈 **ЧИТАЙ ПЕРВЫМ!**
   - Текущий статус сборки
   - Как загрузить прошивку на плату
   - Что делать, если проблемы

2. **[QUICKSTART.md](QUICKSTART.md)** — полный чек-лист в 8 фаз (после загрузки)

## 📚 Документация по темам

### Если прошивка не загружается на плату
→ [UPLOAD_TROUBLESHOOTING.md](UPLOAD_TROUBLESHOOTING.md)

### Если прошивка загружена, но радио не работает  
→ [PINOUT_CHECK.md](PINOUT_CHECK.md) (проверка пинов мультиметром)

### Если нужно тестировать UART
→ [uart_test.py](uart_test.py) (Python-скрипт) или [QUICKSTART.md](QUICKSTART.md) фаза 6

### Если нужно изменить настройки
→ [include/config.h](include/config.h) (частоты, роли, пины, мощность)

## 📋 Структура проекта

```
firmware/
├── src/
│   └── main.cpp                 ← вся логика маяка
├── include/
│   └── config.h                 ← все настройки (пины, частоты, мощность)
├── platformio.ini               ← конфиг сборки
├── README.md                    ← общее описание
├── STATUS_AND_NEXT_STEPS.md     ← ЧИТАЙ ПЕРВЫМ
├── UPLOAD_TROUBLESHOOTING.md    ← если не загружается
├── PINOUT_CHECK.md              ← проверка пинов
├── QUICKSTART.md                ← полный процесс (8 фаз)
└── uart_test.py                 ← скрипт для тестирования
```

## ⚡ Быстрые команды

```bash
# Собрать прошивку
cd firmware && pio run

# Загрузить на плату
pio run -t upload

# Открыть консоль (отладочный вывод)
pio device monitor -b 115200

# Тестировать UART
python uart_test.py COM6
```

## ✅ Статус

- ✅ Прошивка: **ГОТОВА К ЗАГРУЗКЕ** (собирается без ошибок)
- ✅ Частота: **900 МГц** (вместо недостижимых 388 МГц)
- ✅ Функционал: **ПОЛНЫЙ** (TX/RX статуса, открытый формат, RSSI/SNR)
- ❓ Загрузка на плату: **ТРЕБУЕТ USB кабеля** (см. STATUS_AND_NEXT_STEPS.md)

## 🔧 Изменение параметров

Всё настраивается в **`include/config.h`**:

| Параметр | По умолчанию | Описание |
|----------|---------|---------|
| `BEACON_TX_FREQ_MHZ` | 900.000 | Частота передачи этого устройства |
| `BEACON_RX_FREQ_MHZ` | 900.200 | Частота приёма (маяк от второго устройства) |
| `LORA_SPREADING_FACTOR` | 9 | 7-12, больше = дальше но медленнее |
| `LORA_TX_POWER_DBM` | 17 | Мощность передачи (в пределах разрешений) |
| `PIN_LORA_NSS` | 5 | Пин CS (проверь мультиметром!) |
| `PIN_LORA_SCK` | 18 | Пин SCK |
| `PIN_LORA_MISO` | 19 | Пин MISO |
| `PIN_LORA_MOSI` | 23 | Пин MOSI |
| `PIN_LORA_RST` | 14 | Пин RESET |
| `PIN_LORA_DIO0` | 26 | Пин прерывания |

## 📞 Поддержка

1. Прочитай [STATUS_AND_NEXT_STEPS.md](STATUS_AND_NEXT_STEPS.md) — там 90% ответов
2. Если проблема с загрузкой — [UPLOAD_TROUBLESHOOTING.md](UPLOAD_TROUBLESHOOTING.md)
3. Если радио не работает — [PINOUT_CHECK.md](PINOUT_CHECK.md)
4. Если что-то непонятно — [QUICKSTART.md](QUICKSTART.md) с полным чек-листом
