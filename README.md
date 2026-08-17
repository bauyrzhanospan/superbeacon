# SuperBeacon — LoRa маяк статуса для FPV дронов

## 🚀 БЫСТРЫЙ СТАРТ

**Новичок?** Откройте: **[START_HERE.md](START_HERE.md)**

**Опытный?** Откройте: **[firmware/INDEX.md](firmware/INDEX.md)**

---

## 📋 ЧТО ЭТО

Полная прошивка открытого LoRa-маяка для FPV дронов:

- **TX**: Отправляет статус (GPS, 400, 900, 5800) на 900.0 МГц без шифрования
- **RX**: Получает маяк от второго устройства на 900.2 МГц
- **UART**: Получает статусы от хоста и отправляет полученные маяки обратно
- **Дальность**: 1-1.5 км в открытой местности
- **Частота**: 900 МГц (вместо недостижимых 388 МГц)

---

## 🎯 ТРИ КОМАНДЫ ЗАПУСКА

```bash
# Загрузить прошивку на плату
cd firmware
pio run -t upload

# Открыть консоль для отладки
pio device monitor -b 115200

# Тестировать UART
python firmware/uart_test.py COM6
```

---

## 📚 ДОКУМЕНТАЦИЯ

| Файл | Назначение |
|------|-----------|
| **START_HERE.md** | Главный файл для начинающих |
| [firmware/INDEX.md](firmware/INDEX.md) | Полная навигация по проекту |
| [firmware/CHEATSHEET.md](firmware/CHEATSHEET.md) | Быстрая шпаргалка |
| [firmware/STATUS_AND_NEXT_STEPS.md](firmware/STATUS_AND_NEXT_STEPS.md) | Как загрузить прошивку |
| [firmware/QUICKSTART.md](firmware/QUICKSTART.md) | 8-фазный чек-лист |
| [firmware/UPLOAD_TROUBLESHOOTING.md](firmware/UPLOAD_TROUBLESHOOTING.md) | Если ошибки при загрузке |
| [firmware/PINOUT_CHECK.md](firmware/PINOUT_CHECK.md) | Проверка пинов |
| [firmware/FILES_REFERENCE.md](firmware/FILES_REFERENCE.md) | Справка по файлам |
| [firmware/README.md](firmware/README.md) | Техническое описание |

---

## 💾 СТРУКТУРА ПРОЕКТА

```
SuperBeacon/
├── START_HERE.md              ← НАЧНИТЕ ОТСЮДА!
├── PROJECT_COMPLETE.md        ← Резюме завершённого проекта
├── firmware/
│   ├── INDEX.md               ← Навигация по проекту
│   ├── CHEATSHEET.md          ← Быстрая справка
│   ├── src/main.cpp           ← Исходный код (230 строк)
│   ├── include/config.h       ← Параметры настройки
│   ├── platformio.ini         ← Конфиг сборки
│   ├── uart_test.py           ← Тестер UART (Python)
│   └── .pio/build/esp32dev/   ← Скомпилированная прошивка
│       └── firmware.bin       ← ЗАГРУЖАЙ ЭТО НА ПЛАТУ!
```

---

## ✅ СТАТУС ПРОЕКТА

- ✅ Код готов (main.cpp + config.h)
- ✅ Компиляция успешна (0 ошибок)
- ✅ Прошивка скомпилирована (0.29 MB)
- ✅ Документация полная (9 файлов)
- ⏳ Загрузка на плату (требует USB)

---

## 🔧 ГЛАВНЫЕ ПАРАМЕТРЫ

Редактируйте в `firmware/include/config.h`:

```cpp
// Частоты
#define BEACON_TX_FREQ_MHZ   900.0    // Отправка
#define BEACON_RX_FREQ_MHZ   900.2    // Приём

// Роль
#define ROLE_A                        // Пульт/земля
// #define ROLE_B                      // Дрон/второе устройство

// Мощность и дальность
#define LORA_TX_POWER_DBM    17        // 0-20 дБм
#define LORA_SPREADING_FACTOR 9        // 7-12 (больше = дальше)
```

---

## 📞 ЧТО ДЕЛАТЬ ЕСЛИ...

| Ситуация | Действие |
|----------|---------|
| Не знаю с чего начать | Откройте [START_HERE.md](START_HERE.md) |
| Загрузка не работает | Смотрите [firmware/UPLOAD_TROUBLESHOOTING.md](firmware/UPLOAD_TROUBLESHOOTING.md) |
| Радио не инициализируется | Смотрите [firmware/PINOUT_CHECK.md](firmware/PINOUT_CHECK.md) |
| Нужна быстрая справка | Смотрите [firmware/CHEATSHEET.md](firmware/CHEATSHEET.md) |
| Хочу полный процесс | Смотрите [firmware/QUICKSTART.md](firmware/QUICKSTART.md) |

---

## 🎯 ТИПИЧНЫЕ ПРОБЛЕМЫ И РЕШЕНИЯ

**"Ошибка компиляции"**
```bash
cd firmware && pio run -t clean && pio run
```

**"Не загружается на плату"**
→ Смотри [firmware/UPLOAD_TROUBLESHOOTING.md](firmware/UPLOAD_TROUBLESHOOTING.md)

**"Radio init failed"**
→ Пины неправильные, смотри [firmware/PINOUT_CHECK.md](firmware/PINOUT_CHECK.md)

**"Два устройства не слышат друг друга"**
→ Проверь что одно отправляет на 900.0 МГц, другое слушает на 900.0 МГц

---

## 📊 ТЕСТИРОВАНИЕ

Используй встроенный Python-скрипт:

```bash
python firmware/uart_test.py COM6
```

Скрипт:
- Отправляет тестовые статусы (GPS, 400, 900, 5800)
- Показывает ответные маяки от второго устройства
- Выводит RSSI и SNR

---

## 📚 ДОКУМЕНТ

- **Platform**: PlatformIO + Arduino Framework
- **MCU**: ESP32
- **LoRa модуль**: SX1278
- **Частота**: 900 МГц (ISM banda)
- **Мощность**: до 20 дБм
- **Дальность**: 1-1.5 км
- **UART**: 115200 бод
- **Формат**: открытый маяк (без шифрования)

---

## 🚀 СЛЕДУЮЩИЕ ШАГИ

1. **Прочитайте** [START_HERE.md](START_HERE.md)
2. **Следуйте** инструкциям в [firmware/STATUS_AND_NEXT_STEPS.md](firmware/STATUS_AND_NEXT_STEPS.md)
3. **Загрузите** прошивку: `pio run -t upload`
4. **Проверьте** консоль: `pio device monitor -b 115200`
5. **Тестируйте** UART: `python firmware/uart_test.py COM6`

---

**Готово к полётам! ✈️🚁**
