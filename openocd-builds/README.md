# Автономные сборки OpenOCD для Windows

Обе сборки взяты из официальных релизов GitHub 29 декабря 2026 года. Исполняемые файлы и скрипты каждой сборки нужно использовать вместе. В этой папке сохранены исходные ZIP и распакованные файлы, всего 38 219 069 байт без учёта этого документа. Установщики и драйверы не запускались.

| Сборка | Исполняемый файл | Папка для параметра `-s` | Конфигурации |
|---|---|---|---|
| [xPack OpenOCD 0.12.0-7](https://github.com/xpack-dev-tools/openocd-xpack/releases/tag/v0.12.0-7) | `xpack/bin/openocd.exe` | `xpack/openocd/scripts` | 356 target, 429 board, 154 interface |
| [Espressif OpenOCD v0.12.0-esp32-20261216](https://github.com/espressif/openocd-esp32/releases/tag/v0.12.0-esp32-20261216) | `espressif/bin/openocd.exe` | `espressif/share/openocd/scripts` | 417 target, 498 board, 163 interface |

Для распространённых Cortex-M начните с xPack. Сборка Espressif содержит дополнительные конфигурации для ESP. В обоих пакетах есть поддержка J-Link, ST-Link, FTDI и CMSIS-DAP. Для SmartFusion A2F и FlashPro используйте сборку Microsemi из отдельного каталога проекта.

xPack содержит 64-разрядный файл AMD64. Команда `--version` возвращает `0.12.0+dev-02228-ge5888bda3-dirty`. В официальном архиве Espressif с обозначением `win64` находится исполняемый файл x86 (PE Machine 0x014C), который запускается на проверенной Windows x64. Версия программы — `v0.12.0-esp32-20261216`.

## Проверка загрузки

Размеры архивов и SHA-256 сверены с метаданными релизов GitHub до распаковки.

| Архив | Байт | SHA-256 |
|---|---:|---|
| [xpack-openocd-0.12.0-7-win32-x64.zip](https://github.com/xpack-dev-tools/openocd-xpack/releases/download/v0.12.0-7/xpack-openocd-0.12.0-7-win32-x64.zip) | 3 225 998 | `6bfd3c97135aafef8affc9af1acf34fd0e2b9ca26044506f6abd7f95b7630052` |
| [openocd-esp32-win64-0.12.0-esp32-20261216.zip](https://github.com/espressif/openocd-esp32/releases/download/v0.12.0-esp32-20261216/openocd-esp32-win64-0.12.0-esp32-20261216.zip) | 3 855 100 | `5633a982c2e8585ba074f9e5f0fecde5096aab740172c8e3eb13e93cde4dacbb` |

Проверены версия, список встроенных драйверов и загрузка скриптов для J-Link, ST-Link и Olimex ARM-USB-TINY-H с `target/stm32f4x.cfg`. Использовался режим `noinit`, исключающий инициализацию оборудования. Прошивка плат не проверялась.

Для повторной проверки из этой папки в PowerShell выполните

```powershell
Get-FileHash -Algorithm SHA256 -Path .\*.zip
& .\xpack\bin\openocd.exe -c 'noinit' -c 'echo [adapter list]; shutdown'
& .\espressif\bin\openocd.exe -c 'noinit' -c 'echo [adapter list]; shutdown'
```

## Лицензии

Исполняемые файлы OpenOCD указывают GNU GPL v2. В составе xPack находятся [условия OpenOCD](xpack/distro-info/licenses/openocd-0.12.0/COPYING) и [лицензии зависимостей](xpack/distro-info/licenses/). Для Espressif доступны [условия в исходном коде релиза](https://github.com/espressif/openocd-esp32/blob/v0.12.0-esp32-20261216/COPYING) и [каталог лицензий](https://github.com/espressif/openocd-esp32/tree/v0.12.0-esp32-20261216/LICENSES).
