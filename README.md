# 7-Zip File Manager для RED OS 8

GUI-реплика оригинального **7-Zip File Manager** (`7zFM.exe` 19.00, Igor Pavlov) для Linux:
C++17 + Qt 5.15 Widgets, бэкенд архивации — системный `7zz` из пакета `7zip`.

A faithful GUI replica of the classic 7-Zip File Manager for Linux (RED OS 8),
built on C++17 / Qt 5.15 with the system `7zz` as the archive backend.

![Скриншот: русский интерфейс](docs/screenshot-ru.png)

## Возможности

- Две панели, как в 7zFM (F9 — скрыть правую); навигация, история папок, автообновление
- Виды: таблица / список / крупные и мелкие значки; сортировка по колонкам; плоский режим
- Операции через `7zz`: распаковка, добавление в архив, тест архива, контрольные суммы
  (CRC-32/MD5/SHA-1/SHA-256), создание/удаление/переименование файлов и папок
- **Русский интерфейс по умолчанию**; переключение ru/en в «Настройки → Язык» с живым
  перестроением окна; встроенные переводы и корректные русские склонения (CLDR one/few/many)
- Светлая/тёмная темы (в т.ч. следование системной), масштаб интерфейса и размера шрифта, HiDPI
- Встроенные шрифты — приложение не зависит от системного набора
- RPM-пакет для RED OS 8

## Установка (RED OS 8)

```bash
# зависимые пакеты из репозитория
sudo dnf install 7zip qt5-qtbase
# RPM из Releases этого репозитория
sudo dnf install ./7zip-gui-0.2.0-1.red80.x86_64.rpm
```

## Сборка из исходников

```bash
sudo dnf install gcc-c++ cmake qt5-qtbase-devel 7zip
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build          # либо: rpmbuild -bb packaging/rpm/7zip-gui.spec
```

## Headless-тестовые хуки

С `QT_QPA_PLATFORM=offscreen`:

| Переменная | Действие |
|---|---|
| `SEZ7_SHOT=<файл.png>` | скриншот окна, затем выход |
| `SEZ7_DUMP=1` | отладочный дамп состояния (язык, шрифты, панели) |
| `SEZ7_TR=1` | проверка встроенного переводчика и склонений |
| `SEZ7_LANG=ru\|en` | язык интерфейса (переопределяет настройку) |
| `SEZ7_THEME=dark\|light` | тема оформления |
| `SEZ7_NAV=<путь>` | перейти левой панелью в каталог/архив |
| `SEZ7_RELAUNCH=ru\|en` | проверить живое переключение языка |

## Структура репозитория

- `src/` — приложение (Qt Widgets; `src/i18n.cpp` — встроенные переводы ru/en)
- `analysis/`, `resources/` — извлечённые GUI-ресурсы оригинального 7zFM
  (макеты диалогов, меню, таблицы строк, битмапы) — источник макетов
- `fonts/` — встроенные шрифты
- `deploy/` — .desktop-файл
- `packaging/rpm/` — spec-файл RPM
- `PLAN.md`, `RESOURCES.md` — план работ и карта ресурсов оригинала

Ресурсы интерфейса принадлежат Igor Pavlov (7-Zip, LGPL); код реплики — самостоятельный.