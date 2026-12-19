# PlayStation Eye (PS3 Eye) — драйвер, DirectShow-фильтр и захват для Windows

Полный набор для Sony PlayStation Eye на Windows 10/11 x64:

- WinUSB-драйвер для проприетарного видео-интерфейса камеры;
- **DirectShow-фильтр «PS3 Eye Camera»** — камера видна как обычная веб-камера в
  DirectShow-приложениях (OBS, Discord, Zoom и т. д.);
- **установщик `PS3EyeSetup.exe`** — одной кнопкой ставит драйвер и регистрирует фильтр;
- C++-библиотека, Win32 GUI с превью/записью и консольная утилита.

Сборка и тесты выполнены на реальной камере `USB\VID_1415&PID_2000` (сенсор OV7721)
под Windows 11 (10.0.26200).

![GUI](docs/screenshot.png)

## Быстрая установка через exe

1. Запустите `build\PS3EyeSetup.exe` (Windows запросит UAC — разрешите).
2. Нажмите **«Установить»**.
3. Дождитесь сообщения «Готово!». При необходимости переподключите камеру.
4. В Discord/OBS/Zoom выберите камеру **«PS3 Eye Camera»**
   (в Discord: Настройки → Голос и видео → Камера).

Что делает установщик:

1. добавляет `driver/ps3eye_driver.cer` в `LocalMachine\Root` и
   `LocalMachine\TrustedPublisher` (старые сертификаты «PS3 Eye WinUSB» удаляются);
2. устанавливает WinUSB-пакет `ps3eye_winusb.inf` для `USB\VID_1415&PID_2000&MI_00`
   через `pnputil` (`winusb.sys` — штатный подписанный драйвер Microsoft);
3. копирует DirectShow-фильтр в `C:\Program Files\PS3Eye\ps3eye_dshow.dll`;
4. регистрирует фильтр в категории DirectShow `CLSID_VideoInputDeviceCategory`
   под именем **PS3 Eye Camera**.

Аудио-интерфейс камеры (`MI_01`) не изменяется — он и так работает через стандартный
USB Audio Windows. Перезагрузка не требуется.

Тихие режимы (для командной строки/автоматизации):

```powershell
.\build\PS3EyeSetup.exe /silent              # установить драйвер + фильтр
.\build\PS3EyeSetup.exe /silent /uninstall   # удалить фильтр и драйвер
```

Установщик — обычный exe (GUI-подсистема), но не подписан коммерческим сертификатом:
SmartScreen может предупредить — выбирайте «Подробнее → Выполнить в любом случае».
Драйверный каталог подписан самоподписанным сертификатом, который установщик сам
добавляет в доверенные. Отпечаток сертификата:
`4D16783A630D16999D7AAE7CB16DB1E36699C310`.

Удаление:

- кнопка **«Удалить»** в `PS3EyeSetup.exe` (удаляет фильтр, драйвер и сертификат);
- либо `.\scripts\uninstall-driver.ps1` (только WinUSB-драйвер);
- либо `.\build\PS3EyeSetup.exe /silent /uninstall`.

Проверить DirectShow-фильтр из консоли (если установлен ffmpeg):

```powershell
ffmpeg -list_devices true -f dshow -i dummy
# в списке должно быть: "PS3 Eye Camera" (video)
ffmpeg -f dshow -i video="PS3 Eye Camera" -frames:v 1 test.png
```

Альтернатива, только драйвер (без DirectShow-фильтра):
`powershell -ExecutionPolicy Bypass -File .\scripts\install-driver.ps1`.

## DirectShow-фильтр

DirectShow-фильтр по стандарту COM — это **DLL** (`build\ps3eye_dshow.dll`,
исходник `src/dshow_filter.cpp`), а не exe. Exe — это установщик `PS3EyeSetup.exe`,
который встраивает DLL и драйвер и сам всё регистрирует.

- Фильтр: in-process COM-сервер, CLSID `{B3F7A1D2-6C4E-4E9A-9B2F-1C7D5A8E3F21}`,
  категория `CLSID_VideoInputDeviceCategory`, имя «PS3 Eye Camera».
- Один выходной пин `Output` (`PIN_CATEGORY_CAPTURE`), интерфейсы `IPin`,
  `IAMStreamConfig`, `IKsPropertySet` (категория пина).
- Форматы: **YUY2** и **RGB24 (BGR-DIB)**, разрешения **640×480 (VGA)** и
  **320×240 (QVGA)**, частота **30** и **60** fps. По умолчанию — YUY2 640×480@30.
- Данные берутся из той же библиотеки `ps3eye` (WinUSB), конвертация выполняется в
  потоке фильтра; автоусиление и авто-баланс белого включены.
- Фильтр x64. 32-битные приложения требуют отдельной x86-сборки DLL.
- Свойства камеры (яркость/контраст/экспозиция) через DirectShow property pages не
  реализованы; для ручной настройки используйте `ps3eye-gui.exe` или `ps3eye-cli.exe`
  (но не одновременно с Discord/OBS — камера может открываться только одним
  приложением).

Проверено через `ffmpeg -f dshow`:

- устройство «PS3 Eye Camera» появляется в списке DirectShow;
- захват YUY2 640×480@30 и 320×240@30, RGB24 640×480@30 — кадры корректные;
- `ffprobe`/`ffmpeg` успешно декодируют записанные файлы.

**Про Discord/OBS/Zoom/«Камеру» Windows.** OBS, Zoom и большинство сборок Discord
перечисляют DirectShow-камеры (современные Chromium/Discord умеют показывать и
DirectShow-only устройства). В самом интерфейсе Discord установка не проверялась
автоматически — после установки выберите «PS3 Eye Camera» в настройках камеры. Если
ваша сборка Discord использует только Media Foundation и камеру не видит, потребуется
отдельная Media Foundation-камера (в проект не входит). Встроенное приложение «Камера»
Windows работает через Media Foundation и DirectShow-фильтр не увидит.

## Состав проекта

| Путь | Назначение |
|---|---|
| `build\PS3EyeSetup.exe` | Установщик: WinUSB-драйвер + DirectShow-фильтр (встроены внутрь) |
| `build\ps3eye_dshow.dll` | DirectShow-фильтр «PS3 Eye Camera» (для ручной регистрации `regsvr32`) |
| `build\ps3eye-gui.exe` | GUI: превью, настройки, снимки PNG, запись AVI |
| `build\ps3eye-cli.exe` | CLI: `list`, `info`, `still`, `burst`, `record`, `bench` |
| `src\dshow_filter.cpp` | Исходник DirectShow-фильтра |
| `installer\ps3eye_setup.cpp` | Исходник установщика exe |
| `installer\embedded_payload.hpp` | Сгенерированные встроенные данные (генерируется `tools\embed_payload.ps1`) |
| `driver\` | `ps3eye_winusb.inf`, подписанный `ps3eye_winusb.cat`, `ps3eye_driver.cer`, `.cdf` |
| `include\ps3eye\ps3eye.hpp` | Публичный C++ API библиотеки |
| `src\ps3eye.cpp` | WinUSB (overlapped I/O), протокол OV534/OV772x, разбор кадров, debayer |
| `src\image_io.*`, `src\avi_writer.*` | PNG/JPG/BMP и AVI MJPEG без внешних зависимостей |
| `apps\ps3eye_cli.cpp`, `apps\ps3eye_gui.cpp` | CLI и GUI |
| `scripts\build.ps1`, `CMakeLists.txt` | Сборка всего (Zig C++ или MSVC/MinGW через CMake) |
| `scripts\install-driver.ps1`, `uninstall-driver.ps1` | Установка/удаление только WinUSB-драйвера |
| `tools\embed_payload.ps1`, `tools\signcat.cpp` | Вспомогательные инструменты сборки/подписи |
| `third_party\stb\stb_image_write.h` | Кодирование PNG/JPG (public domain / MIT) |

## Как это работает

- У камеры два интерфейса: `MI_00` — проприетарный видео-поток (не UVC), `MI_01` —
  обычное USB Audio-устройство с четырьмя микрофонами.
- WinUSB-драйвер привязывается только к `MI_00`.
- Видео идёт через bulk IN endpoint `0x81`: блоки по 2048 байт с 12-байтным
  UVC-заголовком; кадр — 8-битный Bayer 640×480 (307200 байт) или 320×240 (76800 байт).
  Библиотека собирает кадры, делает debayer в BGR/RGB/BGRA/RGBA/Gray.
- DirectShow-фильтр — это мост между DirectShow-графом и библиотекой: он отдаёт
  приложению кадры в YUY2/RGB24 и поддерживает выбор формата через `IAMStreamConfig`.
- Аудио камеры работает через штатный USB Audio Windows (устройство
  «USB Camera-B4.09.24.1»); CLI/GUI/DirectShow-фильтр звук не записывают.

## GUI и CLI

Запустите `build\ps3eye-gui.exe`: превью, VGA/QVGA, FPS, автоусиление/баланс белого,
ползунки Exposure/Gain/Brightness/Contrast/Sharpness, Flip H/V, тестовая таблица,
кнопки `Snapshot PNG`, `Record AVI` и `Open captures folder`. Файлы сохраняются в
`captures` рядом с exe.

CLI:

```powershell
.\build\ps3eye-cli.exe list
.\build\ps3eye-cli.exe info
.\build\ps3eye-cli.exe still photo.png --warmup 800 --stats
.\build\ps3eye-cli.exe still qvga.jpg --size qvga --fps 120 --exposure 180 --gain 32
.\build\ps3eye-cli.exe burst frames --frames 10 --ext jpg --quality 90
.\build\ps3eye-cli.exe record video.avi --seconds 5 --fps 30 --stats
.\build\ps3eye-cli.exe bench --seconds 3 --fps 60
```

Опции: `--device N`, `--size vga|qvga`, `--fps N`, `--warmup MS`, `--auto-gain 0|1`,
`--awb 0|1`, `--exposure`, `--gain`, `--brightness`, `--contrast`, `--sharpness`,
`--saturation`, `--hue`, `--red/--green/--blue`, `--flip-h`, `--flip-v`,
`--test-pattern`, `--quality N`, `--stats` (полностью — `ps3eye-cli.exe --help`).

Режимы: VGA — 83, 75, 60, 50, 40, 30, 15 fps; QVGA — 290, 205, 187, 150, 137, 125, 100,
90, 75, 60, 50, 40, 37, 30 fps. Самые высокие (VGA 83, QVGA 205/290) в PS3EYEDriver
помечены как частично повреждённые — при артефактах берите VGA ≤ 75 или QVGA ≤ 187.

## Использование библиотеки C++

```cpp
#include <ps3eye/ps3eye.hpp>

using namespace ps3eye;

Camera cam;
if (!cam.open()) { /* cam.lastError() */ }
if (!cam.initialize(Resolution::VGA, 60)) { /* ошибка */ }
cam.setAutoGain(true);
cam.setAutoWhiteBalance(true);
if (!cam.start()) { /* ошибка */ }

Frame frame;
if (cam.getFrame(frame, Format::BGR, 1000)) {
    // frame.width, frame.height, frame.data (BGR, 3 байта/пиксель)
}
cam.stop();
```

API: `Camera::listDevices()`, `open()/openIndex()`, `initialize(res, fps)`, `start()/stop()`,
`getFrame(frame, format, timeoutMs)`, `setFramerate`, ручные настройки, `setRegister`/
`getRegister`, `sensorId()`, `framesCaptured()`, `framesDropped()`. Форматы: `Bayer`, `BGR`,
`RGB`, `BGRA`, `RGBA`, `Gray`. Объект `Camera` захватывает в собственном потоке;
вызывайте `getFrame` из одного потока-потребителя.

## Сборка

Готовые exe/DLL уже лежат в `build`. Пересборка всего (CLI, GUI, DirectShow DLL,
встраивание в установщик, setup exe):

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -ZigExe C:\path\to\zig.exe
```

Проверено с Zig 0.17.1 (`-target x86_64-windows-gnu`, Clang + libc++; MSVC не нужен).
Скрипт по шагам: CLI → GUI → `ps3eye_dshow.dll` → `tools\embed_payload.ps1` →
`PS3EyeSetup.exe`.

MSVC/MinGW через CMake (есть `CMakeLists.txt`, нужны VS Build Tools + Windows SDK):

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release
```

В этой среде CMake-ветка не проверялась; проверена сборка через Zig.

## Проверенные результаты

Камера `VID_1415&PID_2000`, сенсор `0x7721`:

| Проверка | Результат |
|---|---|
| VGA 640×480, 60 fps (напрямую через библиотеку) | 60.02 fps, без разрывов/потерь |
| QVGA 320×240, 187 fps | 187.34 fps |
| QVGA, запрос 120 fps | выбран 100 fps, 99.92 fps |
| Запись AVI MJPEG VGA 60 fps | 120 кадров / 2.0 с, `ffprobe` OK |
| DirectShow: `ffmpeg -list_devices` | «PS3 Eye Camera» (video) |
| DirectShow: YUY2 640×480@30, 320×240@30 | захват OK, кадры корректные |
| DirectShow: RGB24 640×480@30 | захват OK, кадры корректные |
| Установка/удаление через `PS3EyeSetup.exe /silent` | цикл проверен, аудио не затронуто |

## Ограничения

- Windows x64; это user-mode WinUSB-драйвер, а не kernel-драйвер.
- Камера не UVC; для DirectShow-приложений её представляет наш фильтр. Приложения,
  работающие только через Media Foundation (например, приложение «Камера» Windows),
  устройство не увидят.
- Фильтр только x64; 32-битным приложениям нужна отдельная x86-сборка.
- Поддерживаются сенсоры OV772x (проверено OV7721); клоны с OV7670 (JPEG-поток) — нет.
- Аудио (4 микрофона) доступно через USB Audio Windows; в наших программах захвата
  звука нет.
- AWB/автоэкспозиция сходятся 1–2 секунды; первые кадры могут быть тёмными.
- Самоподписанный сертификат нужно явно добавить в доверенные (это делает установщик).
  Установщик exe не подписан коммерческим сертификатом, возможен предупреждение SmartScreen.
- Один экземпляр камеры: не запускайте `ps3eye-gui/cli` одновременно с Discord/OBS.

## Лицензии

Проект под **GPL-3.0-or-later** (см. `LICENSE`). Таблицы/логика инициализации, разбора
кадров и debayer производны от PS3EYEDriver и Linux `gspca_ov534` (GPL-2.0-or-later);
уведомления — в `THIRD_PARTY_NOTICES.md`. `stb_image_write` — MIT / public domain.

Ссылки:

- [opentrack/PS3EYEDriver](https://github.com/opentrack/PS3EYEDriver)
- [Linux gspca_ov534](https://github.com/torvalds/linux/blob/master/drivers/media/usb/gspca/ov534.c)
- [libwdi/Zadig](https://github.com/pbatard/libwdi)
