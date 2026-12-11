# 7zip-gui — план повторения GUI 7-Zip File Manager на RED OS 8

> Статус: **Phase 0–8 завершены** (анализ, UI-реплика, темы light/dark, масштабирование,
> 7zz-бэкенд, ru-локализация с переключением ru/en; RPM `7zip-gui-0.2.0-1.red80`
> собран и установлен на `redos8-hyperv`).
> Из полировки Phase 8 остаются: drag&drop, контекстное меню.
> Тулкит зафиксирован 2026-12-11: **C++17 + Qt 5.15 Widgets + CMake → RPM-пакет**.
> Дата актуализации окружения: 2026-12-11, тестовая машина `redos8-hyperv`.

## 1. Цель и границы

Повторить интерфейс **7-Zip File Manager** (`7zFM.exe` 19.00) как аккуратное готовое
приложение на **RED OS 8.0.3**, переиспользуя GUI-ресурсы, извлеченные из оригинального
бинарника (иконки, битмапы, меню, диалоги, строки, акселераторы).

**Требования заказчика (2026-12-11):**
- Приложение берёт **7zip как зависимость из репозитория** и работает с ним.
- Максимальное повторение **функционала и внешнего вида** привычного Windows-приложения.
- **Конечная цель — RPM-пакет.**
- Сборка: на тестовой VM (ресурсы можно увеличить) либо на основной машине; RED OS —
  тестовый стенд.

**В объёме:**
- Главное окно: меню-бар, тулбар, две файловые панели, адресная строка, статус-бар.
- Режимы отображения: Details / Large Icons / Small Icons / List; сортировка.
- Диалоги: Options, пароль, прогресс, подтверждение, переименование — по декодированным макетам.
- Операции с архивами через внешний бэкенд `7zz` (add/extract/list/test/hash/bench).
- RPM-пакет с `Requires: 7zip, qt5-qtbase`.
- **Современный простой внешний вид** (без имитации Win32-классики) — требование
  заказчика от 2026-12-11.
- **Две цветовые темы** (light/dark): переключение + следование системной.
- **Масштабирование интерфейса и текста**: HiDPI + настраиваемый масштаб/размер шрифта.

**Вне объёма (отложено):**
- Полная реализация кодеков 7z (используем CLI `7zz` из пакета `7zip`).
- Shell-расширения (`ContextMenuHandlers`, `DragDropHandlers`), SFX, multi-volume.

## 2. Что изучено (источник истины)

Инструменты: **плагин REA** (Ghidra 12.1.4, ephemeral-source-immutable) + собственный
парсер PE-ресурсов `resources/extract_resources.py` (валидирован на обеих конвенциях
смещений `.rsrc`).

Объекты анализа:
| Файл | Роль | SHA256 (префикс) |
|---|---|---|
| `7zFM.exe` | File Manager, PE32+ x86-64, image_base 0x400000 | `e81b44ee…316` |
| `7zG.exe`  | GUI launcher | `2fb898ba…fef` |

Общие свойства: **7-Zip v19.00**, Company «Igor Pavlov», Copyright «(c) 1999-2018 Igor
Pavlov», язык 1049 (ru). FileDescription: «7-Zip File Manager» / «7-Zip GUI».

Извлечено и разложено в `resources/extracted/` (полный индекс — в `RESOURCES.md`):
- **29 диалогов** (18 из 7zFM + 11 из 7zG) — декодирован формат `DLGTEMPLATE`
  (`[style][exstyle][x,y,cx,cy][id][helpID][class][text]`, переход между элементами по
  4-байтному выравниванию). Каждый диалог: контролы, id, координаты, стиль, текст.
- **Главное меню** — из `RT_MENU id=71` (декодирован в `menu_decoded.txt`) и
  авторитетного `analysis/chm/fm/menu.htm`: File / Edit / View / Toolbars / Favorites /
  Tools / Help + акселераторы + сепараторы.
- **240 строк UI** (`strings/string_table.txt`): заголовки колонок, имена операций,
  сообщения об ошибках, параметры перезаписи, контекстное меню оболочки.
- **15 битмапов тулбара** (48×36 и 24×24, 4 bpp → PNG) + иконки `group_1`, `group_100`
  + 13×13 bitmap.
- `RT_VERSION`, `RT_MANIFEST`, `RT_ACCELERATOR` (F1 → Contents).

Оригинал — классическое Win32-приложение: меню-бар + тулбар + **две файловые панели** +
адресная строка + статус-бар + диалоги. Операции с архивами — через `7z.dll`.

## 3. Целевое окружение (проверено по факту, 2026-12-11)

`redos8-hyperv` — RED OS 8.0.3 (Standard Desktop), ядро 6.12.92-1.red80, GNOME 48.8 +
MATE-сессия (seat0, x11), GUI-сессия hermes активна. glibc 2.36, rpm 4.18.2.

**Установлено сейчас:**
| Компонент | Статус |
|---|---|
| gcc / g++ / cc / cmake / ninja / qmake / moc / uic / rcc | **нет** |
| make / pkg-config / git / python3 3.11.15 | есть |
| **7zip-25.01-1.red80** (`7z`, `7za`, `7zz`, `7zr`) | **есть (пакет из репо)** |
| python3-qt5-base-5.15.11 (PyQt5) | есть |
| PyGObject/gi, GTK4, cairo | есть |
| libQt5Widgets.so.5, libQt6Widgets.so.6, libgtk-3/4, libadwaita | есть (runtime) |

**Доступно в репозиториях RED OS (проверено `dnf info`, 2026-12-11):**
| Пакет | Версия | Репозиторий |
|---|---|---|
| `gcc-c++` | 13.3.1 | updates |
| `cmake` | 3.30.6 | updates |
| `qt5-qtbase-devel` | 5.15.18 | updates |
| `rpm-build` | 4.18.2 | updates |
| `python3-qt5` | 5.15.11 | updates |
| `rust` (cargo/rustc) | 1.99.1 | updates |

Шрифты: Noto Sans / Noto Sans Mono / DejaVu. `sudo` требует пароль, группа `wheel` пуста.
На виндхосте нет docker/podman и WSL-дистрибутива → **сборка выполняется на самой VM**
(нативная: совпадают glibc/Qt → RPM без сюрпризов); ресурсы VM при необходимости
увеличиваются.

## 4. Решение по тулкиту (зафиксировано 2026-12-11)

**Основной выбор: C++17 + Qt 5.15 Widgets + CMake → RPM (rpmbuild) на RED OS 8.**

Обоснование:
1. **Внешний вид:** Qt Widgets + QSS — современный простой стиль (не имитация Win32-
   классики), две темы light/dark, масштабирование HiDPI (QT_SCALE_FACTOR/QT_FONT_DPI +
   настройка в приложении). Функциональная точность — по оригиналу (меню/диалоги/операции).
2. **RPM-пакет:** один бинарник + `Requires: 7zip, qt5-qtbase` — «7zip как зависимость из
   репо» в чистом виде (пакет `7zip` уже стоит на машине, provides `/usr/bin/7zz`).
3. **Тулчейн есть в репозитории RED OS** (см. §3): установка на VM одним
   `dnf install gcc-c++ cmake qt5-qtbase-devel rpm-build` (нужен sudo-пароль один раз).
4. Виджетная модель Qt отображает интерфейс 7-Zip FM один-к-одному: две панели →
   `QSplitter` + `QTreeView`; меню/тулбар/адресная строка/статус-бар/диалоги — стандартные
   виджеты (маппинг — RESOURCES.md §5).

**Альтернативы (отклонены):**
- *PyQt5* — идентичная точность (тот же QtWidgets) и нулевая установка, но RPM получается
  скриптовым (noarch); допустим как быстрый прототип UI в той же Qt-модели.
- *Rust + Slint/egui* — один бинарник, но линковка на машине сломана (нет cc/glibc-devel),
  современный визуал дальше от классического Win32, табличный Details-вид писать руками.
- *GTK4 + libadwaita* — «роднее» GNOME, но нет devel-пакетов, ColumnView неудобен для
  колонок.

## 5. Бэкенд операций с архивами

Оригинал использует `7z.dll` (Windows-only). На RED OS:
- **Основной:** `QProcess` к `/usr/bin/7zz` из пакета `7zip` (репозиторий RED OS; на машине
  уже стоит 7zip-25.01-1.red80) — add / extract / list / test / hash / bench / rename.
  RPM объявляет `Requires: 7zip`.
- Машиночитаемый вывод: `7zz … -y -slt -b`; локаль фиксировать (`LANG=C` / `-scs`),
  кодировку — зафиксировать в коде.
- Слой GUI не зависит от бэкенда: абстракция `ArchiveBackend` (list/extract/create/test/
  hash/bench + прогресс-колбэки + отмена), реализация `SevenZZBackend` (QProcess).

## 6. Карта ресурсов (кратко; полный индекс — `RESOURCES.md`)

| Ресурс | Использование в реплике |
|---|---|
| `icons/group_1.ico`, `group_100.ico` | иконка приложения, тулбар |
| `bitmaps/RT_BITMAP_1xx.png` (48×36, 24×24) | кнопки тулбара (Add/Extract/Delete/Test/…) |
| `menu_decoded.txt` + CHM `fm/menu.htm` | структура меню-бара + акселераторы |
| `dialogs/dialog_*.txt` | прототипы `QDialog` (Options=2101, password=3800, progress=97, …) |
| `strings/string_table.txt` | заголовки колонок, имена операций, ошибки, overwrite-опции |
| `version_decoded.txt`, `manifest/` | метаданные, DPI-awareness |
| `accelerators_decoded.txt` | горячие клавиши (F1 → Contents и т.д.) |
| `C:\Program Files\7-Zip\Lang\ru.txt` | локализация (скопировать в ресурсы, Phase 8) |

## 7. Архитектура проекта

```
7zip-gui/
  PLAN.md                      # этот план
  RESOURCES.md                 # индекс извлечённых ресурсов
  CMakeLists.txt               # корневой cmake-проект (Qt5 Widgets)
  src/
    main.cpp                   # точка входа: QApplication, стиль, QSS
    mainwindow.{h,cpp}         # меню + тулбар + панели + адресная строка + статус-бар
    panel.{h,cpp}              # файловая панель (QTreeView): навигация, история, закладки
    filemodel.{h,cpp}          # QAbstractTableModel поверх QDirIterator + сортировка
    views.{h,cpp}              # режимы Details / Large-Small Icons / List
    dialogs/                   # options, password, progress, confirm, rename (по макетам)
    backend/
      archivebackend.{h,cpp}   # интерфейс + SevenZZBackend (QProcess → 7zz)
    style/                     # QSS: классический вид 7-Zip FM
    resources/                 # иконки/битмапы/строки из extracted/ (Qt resource .qrc)
  packaging/
    rpm/7zip-gui.spec          # RPM: Requires: 7zip, qt5-qtbase; %files, .desktop
  tests/                       # smoke-тесты (QT_QPA_PLATFORM=offscreen)
  deploy/                      # проверка на seat0, install-скрипты
```

## 8. Пофазный план работ

- **Phase 0 — выполнено.** Анализ (REA + парсер ресурсов), извлечение 29 диалогов / меню /
  строк / иконок / битмапов, CHM, план.
- **Phase 1 — тулчейн и каркас.** На VM: `sudo dnf install gcc-c++ cmake qt5-qtbase-devel
  rpm-build` (нужен sudo-пароль один раз). CMake-проект, пустое `QMainWindow`, сборка и
  запуск на seat0. *Критерий:* cmake+make проходят на VM, окно открывается.
- **Phase 2 — Меню и тулбар.** Меню-бар по `fm/menu.htm` (7 меню, ~50 пунктов,
  акселераторы); тулбар с извлечёнными битмапами; статус-бар. *Критерий:* совпадает с CHM.
- **Phase 3 — Панели.** Два `QTreeView` в `QSplitter`; навигация (Up One Level, корень `\`,
  история папок, закладки 0–9); адресная строка (`QComboBox`); выделение; Tab-переключение.
- **Phase 4 — Виды и сортировка.** Details (колонки из `string_table.txt`: Name/Type/Size/
  Packed Size/…); Large/Small Icons; List; сортировка Name/Type/Date/Size; Flat View;
  2 Panels (F9).
- **Phase 5 — Диалоги, темы, масштабирование.** Options (2101), пароль (3800), прогресс
  (97), подтверждение удаления/копирования, переименование, checksum — по декодированным
  макетам; QSS: 2 темы (light/dark, follow-system + переключатель); масштаб интерфейса
  и текста (настройка + HiDPI).
- **Phase 6 — Бэкенд 7zz.** `QProcess`: extract / add / view / edit / rename / delete /
  test / bench / hash; прогресс + отмена (Cancel); парсинг `-slt`/`-b`.
- **Phase 7 — RPM.** `packaging/rpm/7zip-gui.spec` (`Requires: 7zip, qt5-qtbase`),
  `rpmbuild -bb`, установка `dnf localinstall`, запуск из пакета на seat0.
  *Критерий:* RPM ставится, тянет зависимости из репо, работает.
- **Phase 8 — Полировка — выполнено (кроме drag&drop/контекстного меню).** Настройки
  (INI вместо реестра `Software\7-Zip\FM`), иконка приложения. Локализация: русский —
  основной язык, переключение ru/en в «Настройки → Язык» с живым перестроением окна;
  переводы встроены в бинарник (`src/i18n.cpp`, словарь QTranslator, терминология из
  официального `Lang/ru.txt`), русские склонения через %n (CLDR one/few/many),
  системная локаль следует языку (ru_RU.UTF-8). Проверено: `SEZ7_TR`, `SEZ7_RELAUNCH`,
  скриншоты ru/en. Осталось: drag&drop, контекстное меню.

## 9. Верификация и критерии приёмки

- RPM-пакет `7zip-gui` ставится на `redos8-hyperv` (`dnf localinstall`), тянет зависимости
  (`7zip`, `qt5-qtbase`) из репозитория, запускается на seat0.
- Меню-бар совпадает с `analysis/chm/fm/menu.htm` (пункты + акселераторы).
- Две панели навигируют по ФС; Details-вид показывает колонки.
- Извлечение/создание архива через `7zz` работает; прогресс-диалог соответствует макетам
  3800/97.
- Иконки и битмапы загружаются из ресурсов; внешний вид современный и простой.
- Переключение light/dark работает; масштаб интерфейса/текста применяется (в т.ч. HiDPI).
- Для CI — запуск с `QT_QPA_PLATFORM=offscreen`.

## 10. Риски и открытые вопросы

- **sudo-пароль на VM** — установка тулчейна требует пароля один раз (`wheel` пуста).
  Альтернатива сборки: контейнер/другая машина (на виндхосте нет docker/WSL-дистрибутива;
  ai100gb по ключу не пустил — только пароль).
- **dnf-таймауты** — `dnf list available` ранее падал по timeout; `dnf info` работает (~40 c).
  Установки запускать с запасом времени.
- **QSS-стилизация** — точный «классический» вид 7-Zip FM (Win32 Common Controls v5)
  придётся подбирать вручную; иконки/битмапы уже извлечены.
- **Парсинг вывода `7zz`** — локаль/кодировка; использовать `-y -slt -b`, фиксировать `LANG=C`.
- **RT_MENU** содержит артефакты формата (слова-маркеры перед отдельными пунктами); для
  меню авторитетен CHM `fm/menu.htm`, RT_MENU — справочный (id команд).
- **Доступ к тестовой машине** только по SSH с ключом; GUI-запуск — через seat0/x11 или
  X forwarding.
