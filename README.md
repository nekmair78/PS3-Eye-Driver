# PlayStation Eye (PS3 Eye) — драйвер, DirectShow-фильтр и захват для Windows

Полный набор для Sony PlayStation Eye на Windows 10/11 x64:

- WinUSB-драйвер для проприетарного видео-интерфейса камеры;
- **DirectShow-фильтр «PS3 Eye Camera»** — камера видна как обычная веб-камера в
  DirectShow-приложениях (OBS, Discord, Zoom и т. д.);
- **установщик `PS3EyeSetup.exe`** — одной кнопкой ставит драйвер и регистрирует фильтр;
- C++-библиотека, Win32 GUI с превью/записью и консольная утилита.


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

## Подробно: что и как написано в драйвере

Ниже описано, что именно лежит в драйверном пакете, какие значения записаны в
INF/фильтре/коде, как идёт обмен с камерой и что делают установочные скрипты.
Всё это — пользовательский WinUSB-драйвер и COM-фильтр; собственного
kernel-драйвера (`.sys`) в проекте нет.

### 1. Краткая карточка значений

| Параметр | Значение |
|---|---|
| VID:PID камеры | `1415:2000` (Sony PlayStation Eye) |
| Видео-интерфейс / аудио-интерфейс | `MI_00` / `MI_01` (MI_01 остаётся на `wdma_usb.inf`) |
| Аппаратный ID видео | `USB\VID_1415&PID_2000&MI_00` |
| Интерфейс устройства (WinUSB GUID) | `{6E3A21D4-3F5B-4C2E-9D8A-2B7C1E4F5A6D}` |
| Класс устройства в Диспетчере | `USBDevice`, GUID `{88BAE032-5A81-49F0-BC3D-A4FF138216D6}` |
| Bulk IN endpoint | `0x81` |
| Проверенный сенсор | OV7721, ID `0x7721` |
| Передача чтения / размер блока / заголовок | 65536 байт / 2048 байт / 12 байт |
| Очередь готовых кадров | 4 кадра |
| Таймаут чтения USB / таймаут `getFrame` по умолчанию | 500 мс / 1000 мс |
| DirectShow CLSID фильтра | `{B3F7A1D2-6C4E-4E9A-9B2F-1C7D5A8E3F21}` |
| Категория DirectShow | `CLSID_VideoInputDeviceCategory` = `{860BB310-5D01-11D0-BD3B-00A0C911CE86}` |
| Имя фильтра / имя пина | `PS3 Eye Camera` / `Output` |
| Формат по умолчанию | YUY2, 640×480, 30 fps |
| Сертификат каталога | `CN=PS3 Eye WinUSB (self-signed)`, отпечаток `4D16783A630D16999D7AAE7CB16DB1E36699C310` |
| Куда ставится DLL фильтра | `%ProgramFiles%\PS3Eye\ps3eye_dshow.dll` |

### 2. Из чего состоит «драйвер»

| Файл / объект | Что это |
|---|---|
| `driver\ps3eye_winusb.inf` | INF-пакет (не драйвер `.sys`!): описывает привязку видео-интерфейса к `winusb.sys` и задаёт GUID интерфейса |
| `driver\ps3eye_winusb.cat` | Цифровой каталог с хешем INF, подписан самоподписанным сертификатом |
| `driver\ps3eye_driver.cer` | Публичная часть сертификата, которой подписан каталог |
| `C:\Windows\System32\drivers\winusb.sys` | Штатный kernel-драйвер Microsoft, уже входящий в Windows; наш пакет его не заменяет |
| `C:\Program Files\PS3Eye\ps3eye_dshow.dll` | Наш DirectShow-фильтр (COM DLL), ставится установщиком |
| `C:\Windows\INF\oemNN.inf` | Опубликованная Windows копия `ps3eye_winusb.inf` после установки (номер `NN` на каждой машине свой; в тесте был `oem71.inf`) |

Таким образом, «наш драйвер» — это **конфигурация WinUSB** для `MI_00` плюс
пользовательская библиотека, которая общается с камерой через WinUSB API, плюс
DirectShow-оболочка для обычных приложений. Ядро Windows не модифицируется.

### 3. Что написано в INF (`driver\ps3eye_winusb.inf`)

Файл состоит из стандартных секций:

- `[Version]`: `Signature = "$Windows NT$"`, `Class = USBDevice`,
  `ClassGuid = {88BAE032-5A81-49F0-BC3D-A4FF138216D6}`,
  `Provider = %ProviderName%`, `CatalogFile = ps3eye_winusb.cat`,
  `DriverVer = 12/15/2026,1.0.0.0`, `PnpLockdown = 1`.
- `[Manufacturer]`: `%ProviderName% = PS3Eye,NTamd64` — только 64-битная Windows.
- `[PS3Eye.NTamd64]`: строка
  `%DeviceDesc% = PS3Eye_Install,USB\VID_1415&PID_2000&MI_00` — сопоставление
  идёт **только** с видео-интерфейсом `MI_00` составного устройства.
- `[PS3Eye_Install]`: `Include = winusb.inf`, `Needs = WINUSB.NT` — установка
  драйвера WinUSB из штатного `winusb.inf` Windows.
- `[PS3Eye_Install.HW]`: `Needs = WINUSB.NT.HW` и
  `AddReg = PS3Eye_DeviceInterface_AddReg` — добавляет в ключ устройства
  `DeviceInterfaceGUIDs` и `DeviceInterfaceGUID` со значением
  `{6E3A21D4-3F5B-4C2E-9D8A-2B7C1E4F5A6D}`. Именно по этому GUID приложение
  находит интерфейс WinUSB.
- `[PS3Eye_Install.Services]`: `Include = winusb.inf`,
  `Needs = WINUSB.NT.Services` — служба/драйвер `WinUSB` и его параметры
  берутся из штатного INF Microsoft.
- `[Strings]`: `ProviderName = "PS3 Eye WinUSB"`,
  `DeviceDesc = "PlayStation Eye Camera (WinUSB)"`.

Пакет **не содержит** `.sys`-файла и не устанавливает службу с собственным
kernel-бинарником. При установке Windows копирует/использует подписанный
Microsoft `winusb.sys` и создаёт для `MI_00` стек `\Driver\WINUSB` поверх
`\Driver\usbccgp`. После успешной установки устройство имеет класс
`USBDevice` и состояние `Started`.

Сертификат `ps3eye_driver.cer` — самоподписанный, с EKU Code Signing;
установщик (или `scripts\install-driver.ps1`) добавляет его в
`Cert:\LocalMachine\Root` и `Cert:\LocalMachine\TrustedPublisher`. Закрытый
ключ сертификата в поставку не входит — в пакете только публичный сертификат и
уже подписанный им `.cat`. Каталог покрывает хеш INF; без доверия сертификату
Windows откажется загрузить пакет (ошибка `0x80096019`/недоверенный корень).

### 4. Что делает WinUSB-слой (`src\ps3eye.cpp`)

Основной класс — `ps3eye::Camera`; вся реализация находится в `struct Camera::Impl`.

**Поиск и открытие устройства.** `Camera::listDevices()` вызывает
`SetupDiGetClassDevsW` с `DIGCF_PRESENT | DIGCF_DEVICEINTERFACE` по GUID
`kDeviceInterfaceGuid`, перебирает интерфейсы через
`SetupDiEnumDeviceInterfaces`, получает путь через
`SetupDiGetDeviceInterfaceDetailW` и имя из `SPDRP_FRIENDLYNAME`.
`Impl::openPath()` открывает путь через `CreateFileW` с
`GENERIC_READ | GENERIC_WRITE`, `FILE_SHARE_READ | FILE_SHARE_WRITE` и
обязательным `FILE_FLAG_OVERLAPPED` (без него `WinUsb_Initialize` возвращает
`ERROR_INVALID_HANDLE`), затем вызывает `WinUsb_Initialize`.

**Поиск endpoint и настройка pipe.** `Impl::configurePipes()` перебирает
альтернативные настройки (`WinUsb_QueryInterfaceSettings`) и pipe
(`WinUsb_QueryPipe`), ищет `UsbdPipeTypeBulk` с адресом `0x81` (IN), при
необходимости вызывает `WinUsb_SetCurrentAlternateSetting`. Для найденного pipe
устанавливаются политики:

- `PIPE_TRANSFER_TIMEOUT = 500` мс;
- `ALLOW_PARTIAL_READS = TRUE`;
- `AUTO_CLEAR_STALL = TRUE`.

**Обмен регистрами.** `Impl::writeRegister()` / `readRegister()` используют
`WinUsb_ControlTransfer` с vendor-запросами:

- запись: `RequestType = 0x40`, `Request = 0x01`, `Value = 0`,
  `Index = регистр`, `Length = 1`;
- чтение: `RequestType = 0xC0`, `Request = 0x01`, `Value = 0`,
  `Index = регистр`, `Length = 1`.

Обмен идёт через `OVERLAPPED` с событием `controlEvent`; ожидание ответа —
до 5000 мс, при таймауте вызывается `CancelIoEx`. Для bulk-чтения поток
захвата использует отдельное событие `readEvent`, `WinUsb_ReadPipe`,
`WinUsb_GetOverlappedResult` и `WaitForSingleObject`.

**Поток захвата.** `Camera::start()` после инициализации камеры создаёт
`std::thread`, выполняющий `Impl::captureLoop()`. Поток в цикле читает до 65536
байт в `transferBuffer`, разбирает полученное через `parseTransfer()` и
останавливается по флагу `stopRequested` или после 10 подряд таймаутов
(`ERROR_SEM_TIMEOUT`/`ERROR_TIMEOUT`). `Impl::stopInternal()` выставляет флаг,
вызывает `CancelIoEx(device, nullptr)`, дожидается `join()`, затем пишет
`0xE0 = 0x09` (стоп потока) и выключает LED.

**Коллекция кадров.** Готовые кадры помещаются в очередь `queue` под
`std::mutex`/`std::condition_variable`. Максимум 4 кадра; при переполнении
старый кадр удаляется, а счётчик `framesDropped` увеличивается. Счётчик
`framesProduced`/`framesCaptured()` считает созданные кадры, `sequence`
начинается с 1. `getFrame()` ждёт кадр до `timeoutMs`, забирает его из очереди
и при необходимости конвертирует формат.

### 5. Протокол OV534/OV772x: регистры и последовательность

Камера управляется через мост OV534 и сенсор OV772x по шине SCCB. В коде
заданы регистры моста:

| Константа | Адрес | Назначение |
|---|---|---|
| `kRegAddress` | `0xF1` | адрес сенсора на SCCB |
| `kRegSubaddr` | `0xF2` | адрес регистра сенсора |
| `kRegWrite` | `0xF3` | данные для записи |
| `kRegRead` | `0xF4` | данные для чтения |
| `kRegOperation` | `0xF5` | операция SCCB |
| `kRegStatus` | `0xF6` | статус операции |

Операции: `0x37` — write 3 байта, `0x33` — write 2 байта (подготовка чтения),
`0xF9` — read 2 байта. `sccbWrite(reg, val)` пишет `0xF2 = reg`,
`0xF3 = val`, `0xF5 = 0x37` и проверяет `0xF6`. `sccbRead(reg)` пишет
`0xF2 = reg`, `0xF5 = 0x33`, проверяет статус, затем `0xF5 = 0xF9`, снова
статус и читает `0xF4`. `sccbCheckStatus()` делает до 5 попыток с паузой 2 мс:
`0x00` — успех, `0x04` — ошибка, `0x03`/иное — повтор.

`Camera::initialize(resolution, fps)` выполняет:

1. `0xE7 = 0x3A` — сброс моста; `0xE0 = 0x08`; пауза 20 мс.
2. `0xF1 = 0x42` — выбрать сенсор OV772x по адресу `0x42`.
3. `0x12 = 0x80` через SCCB — сброс сенсора; пауза 20 мс.
4. Попытка чтения ID сенсора: `0x0A` (старший байт) и `0x0B` (младший);
   результат доступен в `Camera::sensorId()` (на проверенной камере — `0x7721`).
5. Запись таблицы `kOv534Init` — 46 пар «регистр моста = значение»
   (`0x92`, `0x93`, `0x94`, `0x95`, `0xE7`, `0x97` — тактирование/питание,
   адресация `0x1C/0x1D`, размер payload 2048 и кадра 307200, включение
   UVC-заголовка, GPIO и т. п.).
6. Включение LED (`0x21`/`0x23`), запись таблицы `kOv772xInit` (35 пар:
   `0x12 = 0x80`/`0x01`, Bayer RAW 8 бит `0x11 = 0x01`, начальные AWB/шумовые
   параметры и т. д.; в конце `0x0C = 0xC0`).
7. `0xE0 = 0x09` — перевести мост в состояние «стоп»; LED выключить;
   `initialized = true`.

Таблицы `kOv534Init` и `kOv772xInit`, а также таблицы старта режимов
`kBridgeStartVga` (9 записей), `kSensorStartVga` (8), `kBridgeStartQvga` (9),
`kSensorStartQvga` (8) лежат в `src\ps3eye.cpp` (строки 104–236 в версии
1.1.0). Значения перенесены из PS3EYEDriver/Linux `gspca_ov534` и проверены на
реальной OV7721.

`Camera::start()`:

1. пишет таблицу старта моста и сенсора для VGA или QVGA;
2. `writeFrameRate()` записывает частоту: сенсорные `0x11 = r11`,
   `0x0D = r0d`, мост `0xE5 = re5`;
3. `writeAllControls()` применяет все текущие настройки;
4. включает LED, пишет `0xE0 = 0x00` (старт потока) и запускает поток захвата.

Частоты кадров (запрос нормализуется вниз до ближайшей поддерживаемой; если
запрос меньше минимальной — берётся минимальная):

| VGA fps | `0x11` | `0x0D` | `0xE5` |
|---:|---:|---:|---:|
| 83 | `0x01` | `0xC1` | `0x02` |
| 75 | `0x01` | `0x81` | `0x02` |
| 60 | `0x00` | `0x41` | `0x04` |
| 50 | `0x01` | `0x41` | `0x02` |
| 40 | `0x02` | `0xC1` | `0x04` |
| 30 | `0x04` | `0x81` | `0x02` |
| 15 | `0x03` | `0x41` | `0x04` |

| QVGA fps | `0x11` | `0x0D` | `0xE5` |
|---:|---:|---:|---:|
| 290 | `0x00` | `0xC1` | `0x04` |
| 205 | `0x01` | `0xC1` | `0x02` |
| 187 | `0x01` | `0x81` | `0x02` |
| 150 | `0x00` | `0x41` | `0x04` |
| 137 | `0x02` | `0xC1` | `0x02` |
| 125 | `0x01` | `0x41` | `0x02` |
| 100 | `0x02` | `0xC1` | `0x04` |
| 90 | `0x03` | `0x81` | `0x02` |
| 75 | `0x04` | `0x81` | `0x02` |
| 60 | `0x04` | `0xC1` | `0x04` |
| 50 | `0x04` | `0x41` | `0x02` |
| 40 | `0x06` | `0x81` | `0x03` |
| 37 | `0x03` | `0x41` | `0x04` |
| 30 | `0x04` | `0x41` | `0x04` |

В коде самые высокие значения (VGA 83, QVGA 205/290) помечены как частично
повреждённые на части камер; при артефактах используйте VGA ≤ 75 или
QVGA ≤ 187.

Управляющие регистры сенсора:

| Что | Регистр(ы) | Как пишется |
|---|---|---|
| Gain | `0x00` | младшие 4 бита + преобразование битов `0x30`: `0x00→0`, `0x10→0x30`, `0x20→0x70`, `0x30→0xF0`; диапазон 0..63 |
| Auto gain / auto exposure | `0x13` маска `0x05` (AEC + AGC), `0x64` маска `0x03` | установка/сброс битов; при выключении сразу пишутся gain и exposure |
| Exposure | `0x08`, `0x10` | `0x08 = value >> 7`, `0x10 = value << 1` |
| Auto white balance | `0x13` бит `0x02`, `0x63` биты `0xC0` | включение/выключение |
| Red / Green / Blue balance | `0x43` / `0x44` / `0x42` | прямые значения 0..255 |
| Brightness | `0x9B` | 0..255 |
| Contrast | `0x9C` | 0..255 |
| Sharpness | `0x91`, `0x8E` | 0..63 |
| Saturation | `0xA7`, `0xA8` | 0..255 |
| Hue | `0x01` | 0..128, по умолчанию 64 |
| Test pattern | `0x0C` бит 0 | включение/выключение тестовой таблицы |
| LED | `0x21` бит 7, `0x23` бит 7 | включение/выключение |
| Ориентация сенсора | `0x0C` биты `0xC0` | всегда `0xC0` (сенсор не зеркалится аппаратно) |

Значения по умолчанию в библиотеке: gain 20, exposure 255, hue 64,
brightness 20, contrast 0, sharpness 0, saturation 0, red/green/blue 128,
auto gain выключен, AWB включён, flip выключен, test pattern выключен.
`ps3eye-cli` и `ps3eye-gui` по умолчанию включают auto gain и AWB.

**Flip.** `setFlip(h, v)` только сохраняет флаги. `writeFlip()` всегда
повторно записывает в `0x0C` нормальную ориентацию (`0xC0`), а отражение
выполняется программно в `Camera::getFrame()` после debayer (обмен пикселей по
горизонтали/строками по вертикали). Это сделано потому, что аппаратное
зеркалирование сенсора меняет фазу Bayer-матрицы и требует другой коррекции
цвета; программный flip сохраняет правильные цвета и для VGA/QVGA, и при
тестовой таблице.

### 6. Формат потока, кадры и debayer

Камера отдаёт сырой 8-битный Bayer. Bulk-чтение возвращает порции до 65536
байт; внутри они разбиваются на блоки по 2048 байт (`kPayloadSize`). Каждый
блок начинается 12-байтным UVC-заголовком:

| Смещение | Что |
|---:|---|
| 0 | длина заголовка — всегда `12` |
| 1 | флаги: `0x40` ошибка; `0x04` присутствует PTS; `0x02` EOF; `0x01` FID |
| 2..5 | PTS, little-endian `uint32` |
| 6..11 | остальная часть заголовка (не используется) |
| 12.. | полезные данные кадра (до 2036 байт в полном блоке; последний блок кадра может быть короче) |

`parseTransfer()`/`frameAdd()`:

- если PTS или FID изменились — начинается новый кадр; незавершённый
  предыдущий (`INTER_PACKET`) отбрасывается;
- если установлен EOF, кадр принимается только при точном совпадении
  накопленного размера с `width × height` (VGA — 307200 байт, QVGA — 76800);
- иначе данные добавляются как продолжение кадра;
- битый заголовок, `UVC_STREAM_ERR`, отсутствие PTS — кадр отбрасывается до
  следующей смены PTS/FID.

Завершённый кадр копируется в очередь (до 4 кадров). `getFrame(frame, fmt,
timeoutMs)` поддерживает `Format::Bayer`, `BGR`, `RGB`, `BGRA`, `RGBA`,
`Gray`. Debayer реализован шаблоном `debayerRgb` и `debayerGray` по алгоритму
PS3EYEDriver (вход считается GRBG Bayer, соседние пиксели усредняются;
grayscale использует веса 77/151/28). Выходной массив для VGA: BGR/RGB —
921600 байт, BGRA/RGBA — 1228800 байт, Gray/Bayer — 307200 байт; для QVGA —
в 4 раза меньше. `frame.sequence` — номер кадра.

### 7. DirectShow-фильтр (`src\dshow_filter.cpp`)

Фильтр — самодостаточный in-process COM-сервер (DLL), не использующий
DirectShow BaseClasses. Экспортируются стандартные точки входа COM:
`DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer`,
`DllUnregisterServer`; класс-фабрика `ClassFactory` создаёт `CPS3EyeFilter`.

**COM-объекты:**

- `CPS3EyeFilter` — реализует `IBaseFilter` (а через него `IMediaFilter`,
  `IPersist`, `IUnknown`): `Stop`, `Pause`, `Run`, `GetState`,
  `SetSyncSource`/`GetSyncSource`, `EnumPins`, `FindPin`,
  `QueryFilterInfo`, `JoinFilterGraph`, `GetClassID`.
- `CPS3EyePin` — один выходной пин `Output`, реализует `IPin`,
  `IAMStreamConfig` и `IKsPropertySet`. Направление — `PINDIR_OUTPUT`.
  `QueryId`/`QueryPinInfo` возвращают `Output`; `QueryInterface` отдаёт
  `IID_IUnknown`, `IID_IPin`, `IID_IAMStreamConfig`, `IID_IKsPropertySet`.
- `PinEnumerator` и `MediaTypeEnumerator` — реализации `IEnumPins` и
  `IEnumMediaTypes` (по одному пину и 8 форматам).

**Форматы (`kFormats`, порядок важен — первый является выбором по умолчанию):**

| # | Subtype | Разрешение | FPS |
|---:|---|---|---:|
| 0 | YUY2 | 640×480 | 30 |
| 1 | YUY2 | 640×480 | 60 |
| 2 | YUY2 | 320×240 | 30 |
| 3 | YUY2 | 320×240 | 60 |
| 4 | RGB24 | 640×480 | 30 |
| 5 | RGB24 | 640×480 | 60 |
| 6 | RGB24 | 320×240 | 30 |
| 7 | RGB24 | 320×240 | 60 |

Для каждого формата создаётся `AM_MEDIA_TYPE`: `majortype = MEDIATYPE_Video`,
`formattype = FORMAT_VideoInfo`, `pbFormat` — `VIDEOINFOHEADER` с размерами
`rcSource/rcTarget`, `AvgTimePerFrame = 10000000 / fps`, `bFixedSizeSamples =
TRUE`, `lSampleSize` = размер кадра (2 или 3 байта на пиксель),
`biWidth`/`biHeight`, `biBitCount` 16 (YUY2) или 24 (RGB24),
`biCompression = 'YUY2'` или `BI_RGB`.

**Соединение и память.** `CPS3EyePin::Connect()` при `pmt == nullptr`
перебирает форматы, начиная с выбранного, и вызывает
`IPin::ReceiveConnection` у принимающего пина. После успеха:

1. получает `IMemInputPin` через `QueryInterface`;
2. пытается взять аллокатор у downstream (`IMemInputPin::GetAllocator`),
   иначе создаёт `CLSID_MemoryAllocator` (`CoCreateInstance`);
3. выставляет `ALLOCATOR_PROPERTIES`: 4 буфера, размер буфера = размер кадра,
   выравнивание 1, prefix 0 (с учётом `GetAllocatorRequirements`, если он
   задан принимающим пином);
4. вызывает `IMemInputPin::NotifyAllocator(allocator, FALSE)` и
   `IMemAllocator::Commit()`;
5. `Disconnect()` делает `Decommit()` и освобождает ссылки.

**Поток данных.** По `Run()` фильтр открывает камеру (если ещё не открыта),
вызывает `Camera::initialize(res, fps)`, включает auto gain/auto white balance
и `Camera::start()`. Отдельный поток в цикле (таймаут `getFrame` 100 мс, RGB)
берёт кадр, получает sample у аллокатора, заполняет его, выставляет
`SetActualDataLength`, `SetTime(start, stop)` с шагом `10000000 / fps`,
`SetSyncPoint(TRUE)` и отправляет через `IMemInputPin::Receive()`. Если
downstream вернул ошибку, поток завершается. `Stop()`/`Pause()` останавливают
поток и камеру (`Camera::stop()`).

**Конвертация в формат пина.**

- YUY2: два соседних пикселя RGB превращаются в `Y0 U Y1 V` по BT.601 с
  ограниченным диапазоном; компоненты ограничиваются (Y — 16..235, U/V —
  16..240), хром исходно усредняется по двум пикселям.
- RGB24 (`MEDIASUBTYPE_RGB24`): буфер Windows DIB, поэтому байты идут в
  порядке **BGR**, строки — снизу вверх (в `VIDEOINFOHEADER` положительная
  `biHeight`). Поэтому перед выдачей RGB-кадр конвертируется в BGR и
  переворачивается по строкам. YUY2-путь отдаёт строки сверху вниз.

**IAMStreamConfig и категория пина.** `GetNumberOfCapabilities` сообщает 8
возможностей, `GetStreamCaps` возвращает `AM_MEDIA_TYPE` и
`VIDEO_STREAM_CONFIG_CAPS` (размеры, `MinFrameInterval`/`MaxFrameInterval`,
`MinBitsPerSecond`/`MaxBitsPerSecond`), `SetFormat` принимает только
поддерживаемый формат (до соединения; после соединения допускается только уже
выбранный формат), `GetFormat` возвращает текущий.
Через `IKsPropertySet::Get(AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY)` пин
сообщает `PIN_CATEGORY_CAPTURE`; `QuerySupported` отвечает
`KSPROPERTY_SUPPORT_GET`. Это нужно, например, ffmpeg для поиска capture-пина.

**Регистрация.** `DllRegisterServer()` пишет в HKLM:

- `Software\Classes\CLSID\{B3F7A1D2-...}\` — имя «PS3 Eye Camera»;
- `Software\Classes\CLSID\{B3F7A1D2-...}\InprocServer32\` — путь к
  `ps3eye_dshow.dll`, `ThreadingModel = Both`;
- через `IFilterMapper2::RegisterFilter(...)` с `REGFILTER2` (версия 2,
  `MERIT_NORMAL`, один выходной пин, медиатипы YUY2/RGB24, категория пина
  `PIN_CATEGORY_CAPTURE`) — запись в категорию
  `CLSID_VideoInputDeviceCategory\Instance\{B3F7A1D2-...}`.

`DllUnregisterServer()` вызывает `IFilterMapper2::UnregisterFilter` и удаляет
ветку CLSID фильтра. Фильтр регистрируется только как x64-сервер; для
32-битных приложений нужна отдельная x86-сборка. Property pages
(`ISpecifyPropertyPages`/`IAMVideoProcAmp`) не реализованы.

### 8. Установщик `PS3EyeSetup.exe`

Исходник — `installer\ps3eye_setup.cpp`; данные — в сгенерированном
`installer\embedded_payload.hpp`. `tools\embed_payload.ps1` кодирует в Base64
четыре файла: `ps3eye_winusb.inf`, `ps3eye_winusb.cat`,
`ps3eye_driver.cer` и `ps3eye_dshow.dll` (массивы `kInfBase64`,
`kCatBase64`, `kCerBase64`, `kDllBase64`). При запуске установщик декодирует
их через `CryptStringToBinaryA`. Поэтому exe самодостаточен и не требует
PowerShell или соседних файлов драйвера.

**UAC и режимы.** Если процесс не elevated, `WinMain` заново запускает себя
через `ShellExecuteExW(lpVerb = "runas")`. Аргументы (регистронезависимо):

- `/silent`, `-silent`, `/install`, `-install` — тихая установка без окна;
- `/uninstall`, `-uninstall` — тихое удаление.

В GUI-режиме показывается окно класса `PS3EyeSetupWindow` с заголовком
«PS3 Eye — установка», текстовым статусом и кнопками «Установить», «Удалить»,
«Закрыть». Кнопки вызывают `runInstall()` / `runUninstall()`, те — общие
`installEverything()` / `uninstallEverything()`. Результат дописывается в
`%TEMP%\ps3eye_setup.log` в UTF-16LE; тихий режим возвращает 0 при успехе и 1
при ошибке.

**Шаги `installEverything()`:**

1. Создаёт `%TEMP%\ps3eye_setup_<PID>`, записывает туда INF, CAT и CER.
2. Удаляет из `LocalMachine\Root` и `LocalMachine\TrustedPublisher` старые
   сертификаты с subject `PS3 Eye WinUSB (self-signed)`
   (`CertFindCertificateInStore` с `CERT_FIND_SUBJECT_STR_W`).
3. Добавляет новый сертификат через `CertOpenStore` +
   `CertAddEncodedCertificateToStore(..., CERT_STORE_ADD_REPLACE_EXISTING)` в
   оба хранилища `LocalMachine`.
4. Запускает
   `%SystemRoot%\System32\pnputil.exe /add-driver "<temp>\ps3eye_winusb.inf" /install`
   через `CreateProcessW` (без окна, stdout/stderr — во временный
   `ps3eye_process_<PID>.log`, таймаут 120 с; успехом считаются коды 0 и
   259). Вывод pnputil сохраняется в сообщении при ошибке.
5. Удаляет временную папку.
6. Создаёт `%ProgramFiles%\PS3Eye` (берётся переменная `ProgramFiles`, при
   отсутствии — `C:\Program Files`) и записывает туда `ps3eye_dshow.dll`.
7. Загружает DLL через `LoadLibraryW`, вызывает `DllRegisterServer()` и
   выгружает её.
8. Проверяет наличие ключа реестра
   `HKLM\Software\Classes\CLSID\{B3F7A1D2-...}\InprocServer32` и наличие
   интерфейса камеры по GUID через `SetupDiGetClassDevsW` /
   `SetupDiEnumDeviceInterfaces`. В сообщении говорит, найдена ли камера
   сейчас (если нет — предлагает подключить/переподключить).

**Шаги `uninstallEverything()`:**

1. Загружает `ps3eye_dshow.dll` из `%ProgramFiles%\PS3Eye`, вызывает
   `DllUnregisterServer()`, выгружает и удаляет DLL, затем удаляет папку
   `PS3Eye`.
2. Ищет в `%SystemRoot%\INF\oem*.inf` файлы, содержащие строку
   `PS3 Eye WinUSB` (чтобы не зависеть от языка Windows), и для каждого
   запускает `pnputil.exe /delete-driver <oemNN.inf> /uninstall /force`.
3. Удаляет сертификаты с subject `PS3 Eye WinUSB (self-signed)` из
   `LocalMachine\Root` и `LocalMachine\TrustedPublisher`.
4. Аудио-интерфейс (`MI_01`, `wdma_usb.inf`) не затрагивается.

Установщик `PS3EyeSetup.exe` не подписан коммерческим сертификатом (поэтому
SmartScreen может предупредить); драйверный `.cat` подписан самоподписанным
сертификатом, которому установщик доверяет. После установки DirectShow-DLL
должна оставаться на месте: если её удалить или переместить, фильтр перестанет
загружаться.

### 9. Скрипты установки только драйвера

`scripts\install-driver.ps1` — альтернатива без DirectShow-фильтра. Скрипт
сам запрашивает UAC (`Start-Process -Verb RunAs`), удаляет старые сертификаты
«PS3 Eye WinUSB», импортирует `ps3eye_driver.cer` в
`LocalMachine\Root`/`TrustedPublisher`, выполняет
`pnputil /add-driver driver\ps3eye_winusb.inf /install`, проверяет
`Get-PnpDevice` для `USB\VID_1415&PID_2000&MI_00*` (статус `OK`) и пишет
транскрипт в `%TEMP%\ps3eye-driver-install.log`.
`scripts\uninstall-driver.ps1` находит опубликованный `oemNN.inf` по блоку
`ps3eye_winusb.inf` в `pnputil /enum-drivers`, удаляет пакет
`pnputil /delete-driver <oemNN.inf> /uninstall /force` и удаляет сертификаты
по subject. Эти скрипты **не** регистрируют DirectShow-фильтр — для камеры в
Discord/OBS используйте `PS3EyeSetup.exe`.

### 10. Где что лежит в исходниках

| Файл | Ключевые символы и содержимое |
|---|---|
| `include\ps3eye\ps3eye.hpp` | Публичный API `Camera`, `Frame`, `DeviceInfo`, `Resolution`, `Format` |
| `src\ps3eye.cpp` | `Camera::Impl`; таблицы `kRatesVga/Qvga`, `kOv534Init`, `kOv772xInit`, `kBridgeStart*`, `kSensorStart*`; `openPath`, `configurePipes`, `writeRegister/readRegister/controlTransfer`, `sccb*`, `captureLoop`, `parseTransfer/frameAdd`, `Camera::initialize/start/stop/getFrame`, `debayerRgb/debayerGray` |
| `src\dshow_filter.cpp` | `MediaTypeEnumerator`, `PinEnumerator`, `CPS3EyeFilter`, `CPS3EyePin`, `ClassFactory`, `registerFilter`, `Dll*Server`, `rgbToYuy2`, `workerLoop` |
| `installer\ps3eye_setup.cpp` | `installEverything`, `uninstallEverything`, `trustCertificate`, `removeOldCertificates`, `runProcess`, `windowProc`, `WinMain` |
| `installer\embedded_payload.hpp` | Сгенерированные Base64-массивы INF/CAT/CER/DLL (не редактировать вручную) |
| `tools\embed_payload.ps1` | Генерация `embedded_payload.hpp` из `driver\*` и `build\ps3eye_dshow.dll` |
| `tools\signcat.cpp` | Вспомогательная подпись `.cat` через `SignerSign` с импортом PFX командой `PFXImportCertStore(..., PKCS12_NO_PERSIST_KEY)` (закрытый ключ в поставку не входит) |
| `src\image_io.cpp` | PNG/JPG/BMP через `stb_image_write`, преобразование RGB/BGR/Alpha |
| `src\avi_writer.cpp` | Минимальный AVI-контейнер MJPEG: RIFF/hdrl/strl/movi/idx1 |
| `apps\ps3eye_cli.cpp` | CLI: `list`, `info`, `still`, `burst`, `record`, `bench` |
| `apps\ps3eye_gui.cpp` | Win32-окно, превью через GDI DIB (BGR), настройки, снимки, запись AVI |
| `scripts\build.ps1` | Сборка CLI → GUI → `ps3eye_dshow.dll` → генерация payload → `PS3EyeSetup.exe` |
| `scripts\install-driver.ps1`, `uninstall-driver.ps1` | Установка/удаление только WinUSB-драйвера |
| `driver\ps3eye_winusb.cdf` | Описание каталога для `makecat` (пересоздание `.cat`) |

### 11. Чего в драйвере нет

- Нет собственного kernel-драйвера `.sys`, нет загрузки прошивки в камеру.
- Камера не становится UVC-устройством; для DirectShow её представляет
  пользовательский фильтр. Приложения только с Media Foundation (встроенная
  «Камера» Windows) его не видят.
- Нет захвата звука: 4 микрофона камеры идут через стандартный USB Audio
  Windows (`MI_01`, `wdma_usb.inf`), отдельного аудио-кодека/потока в проекте
  нет.
- Нет DirectShow property pages/IAMVideoProcAmp; ручное управление яркостью,
  контрастом, экспозицией — через `ps3eye-gui/cli` или API библиотеки, но не
  одновременно с другим потребителем камеры.
- Нет поддержки OV7670-клонов (JPEG-поток) и 32-битной версии
  DirectShow-фильтра.
- Аппаратный flip сенсора не используется: отражение программное.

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
