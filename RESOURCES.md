# RESOURCES.md — индекс извлечённых ресурсов 7zip-gui

Все ресурсы извлечены из `C:\Program Files\7-Zip\` (7-Zip **19.00**, x64) парсером
`resources/extract_resources.py` и подтверждены REA (Ghidra 12.1.4). Дата: 2026-12-11.

## 0. Исходные бинарники

| Файл | Размер | SHA256 | Роль |
|---|---|---|---|
| `7zFM.exe` | 867 840 | `e81b44ee7381ae3b630488b6fb7e3d9ffbdd9ac3032181d4ccaaff3409b57316` | File Manager |
| `7zG.exe`  | 581 632 | `2fb898bacb587f2484c9c4aa6da2729079d93d1f923a017bb84beef87bf74fef` | GUI launcher |
| `7z.dll`   | 1 679 360 | — | Ядро кодеков (Windows-only) |
| `7-zip.chm`| 108 074 | — | Справка → `analysis/chm/` |

Свойства (RT_VERSION): ProductName «7-Zip», FileDescription «7-Zip File Manager» /
«7-Zip GUI», CompanyName «Igor Pavlov», FileVersion/ProductVersion «19.00»,
LegalCopyright «Copyright (c) 1999-2018 Igor Pavlov», язык 1049 (ru).

## 1. `analysis/chm/` — распакованная справка 7-zip.chm

Распакована `7z.exe x -y` (метод `hh.exe -decompile` молча не сработал).

Ключевые файлы:
- **`fm/menu.htm`** — авторитетное описание меню и горячих клавиш FM (использовать как
  источник истины для меню-бара; см. §5).
- `fm/options.htm`, `fm/about.htm`, `fm/benchmark.htm` — описание Options/About/Benchmark.
- `fm/plugins/7-zip/{add,extract}.htm` — параметры плагина 7-Zip.
- `cmdline/**` — команды и переключатели CLI (для бэкенда `7zz`).
- `general/formats.htm`, `general/7z.htm` — форматы.

## 2. `resources/extracted/7zFM/` — ресурсы File Manager

### 2.1 `dialogs/` — 18 диалогов (RT_DIALOG)
Декодированы в текст: `id`, `class` (STATIC/EDIT/BUTTON/COMBOBOX), `rect` (x,y,cx,cy),
`style`, `text`. Формат DLGTEMPLATE: `[style u32][exstyle u32][x,y,cx,cy][id u16]
[helpID u16][class u16][text UTF-16]`, переход — 4-байтное выравнивание.

| id | Назначение (по строкам/CHM) |
|---|---|
| 94, 95, 96, 98, 99 | стандартные/служебные диалоги |
| **97** | прогресс (Elapsed/Remaining time, %, Speed, Processed) |
| 2101 | **Options → General** (Language + combobox) |
| 2103 | Options (доп. страница) |
| 2200 | выбор/параметры |
| 2300 | confirm (подтверждение) |
| 2400 | overwrite / перезапись |
| 2500 | параметры |
| 2900 | параметры |
| 3500 | Yes/No/Cancel (подтверждение, несколько файлов) |
| **3800** | **Enter password** (метка, password-edit, Show password, OK/Cancel) |
| 6602 | доп. |
| 7300 | доп. |
| 7700 | доп. |

### 2.2 `strings/string_table.txt` — 240 строк UI (RT_STRING)
Карта ID-диапазонов:
- `2,3` — «English»; `409/412/446/448/449` — Close/Continue/Foreground/Paused/отмена.
- `802` — Bookmark.
- **`1004–1096` — заголовки колонок**: Path, Name, Extension, Folder, Size, Packed Size,
  Attributes, Created, Accessed, Modified, Solid, Encrypted, Split, Dictionary, CRC, Type,
  Method, Host OS, File System, User, Group, Blocks, Volumes, 64-bit, Big-endian, CPU,
  Physical Size, Headers Size, Checksum, Virtual Address, ID, Short Name, Sector Size,
  Mode, Symbolic Link, Error, Total Size, Free Space, Cluster Size, Label, … (полный список
  в файле).
- `2101` Options; `2203` All users.
- **`2321–2331` — контекстное меню оболочки**: `<Folder>`, `<Archive>`, Open archive,
  `Extract files...`, `Add to archive...`, Test archive, Extract Here, `Extract to {0}`,
  `Add to {0}`, Compress and email...
- `2407` — temporary archive files.
- **`3001–3020`** — сообщения/ошибки; **`3301–3328`** — имена операций (Extracting,
  Testing, Opening, Scanning, Removing, Adding, Updating, Analyzing, Replicating,
  Repacking, Skipping, Deleting, Header creating).
- **`3403–3426`** — параметры извлечения (Full pathnames, No pathnames, Ask before
  overwrite, Overwrite without prompt, Skip existing, Auto rename, …).
- `3505` `{0} bytes`; **`3701–3769`** — ошибки архива (Unsupported compression method,
  Data error, CRC failed, Wrong password?, …).
- **`6001–6109`** — копирование/перемещение/удаление (Copy/Move to:, Confirm File
  Copy/Delete, Recycle Bin, …); **`6301–6308`** — Create Folder/File.

### 2.3 `bitmaps/` — 15 PNG (RT_BITMAP, через Pillow)
- `RT_BITMAP_100…106` — 48×36, 4 bpp — крупные кнопки тулбара.
- `RT_BITMAP_150…156` — 24×24, 4 bpp — мелкие кнопки/индикаторы.
- `RT_BITMAP_190` — 13×13, 1 bpp — маленький значок.

### 2.4 `icons/` — сгруппированные ICO (RT_GROUP_ICON + RT_ICON)
- `group_1.ico` (48 B GRPICONDIRENTRY, 3 записи) — основная иконка приложения.
- `group_100.ico` (20 B, 1 запись) — иконка тулбара/доп.
- Сырые иконки: 744 / 296 / 3752 / 9128 байт (RT_ICON 100/101/102/103).

### 2.5 `menu_decoded.txt` — RT_MENU id=71 (2318 байт)
Декодировано 90 записей: `[WORD cmd][UTF-16 текст]`, сепараторы = cmd 0, popup-маркеры.
**Авторитетен CHM `fm/menu.htm`** (формат RT_MENU имеет артефакты у отдельных пунктов).
См. §5.

### 2.6 `accelerators_decoded.txt` — RT_ACCELERATOR id=72 (16 байт)
`fVirt=0x0003 key=F1 cmd=960` → **F1 → Contents** (Help). Остальное — см. акселераторы в
текстах меню (`\tEnter`, `\tF3` и т.д.).

### 2.7 `version_decoded.txt`, `version.json`, `manifest.json`, `manifest/`
Метаданные версии (см. §0) и application-манифест (DPI-awareness, common controls).

### 2.8 `raw/` — исходные `.bin` всех ресурсов
Для повторной обработки/отладки (RT_BITMAP_*, RT_MENU_71, RT_ACCELERATOR_72,
RT_VERSION_1, group_1, group_100).

## 3. `resources/extracted/7zG/` — ресурсы GUI launcher
- `dialogs/` — 11 диалогов (94, 95, 97, 98, 99, 3400, 3500, 3800, 4000, 7600, 7699).
- `icons/group_1.ico`, `strings/string_table.txt` (29 строк), `version.json`, `manifest/`.

## 4. REA / Ghidra — результаты анализа

- Сессия REA открыта для `7zFM.exe` (document `target-e81b44ee7381.exe`, image_base
  0x400000, Ghidra 12.1.4, ephemeral-source-immutable).
- Секции 7zFM: `.text` 0x1000/547922, `.rdata` 0x87000/209318, `.data` 0xbb000/4976,
  `.pdata` 0xbd000/52752, `.rsrc` **0xca000/48560** (file off 0xc6600), `.reloc` 0xd6000.
- Корневой каталог `.rsrc` 7zFM: NI=9 → типы 2,3,4,5,6,9,14,16,24
  (ICON, BITMAP, MENU, DIALOG, ACCELERATOR, VERSION, …, MANIFEST).
- Реестровые ключи (из строк): `Software\7-Zip\FM`, `Software\7-Zip\FM\Columns`,
  `Software\7-Zip\`, `\shellex\DragDropHandlers\7-Zip`, `\shellex\ContextMenuHandlers\7-Zip`.
- `inspect_pe_resources` для 7zFM.exe — 52 321 симв. (spill-файл Ghidra), coverage complete,
  46 ресурсов.

## 5. Авторитетная структура меню (из CHM `fm/menu.htm`)

**File:** System · Open `Enter` · Open Inside `Ctrl+PgDn` · Open Inside * · Open Inside # ·
Open Outside `Shift+Enter` · View `F3` · Edit `F4` · Rename `F2` · Copy To... `F5` ·
Move To... `F6` · Delete `Del` · Split file... · Combine files... · Properties `Alt+Enter` ·
Comment `Ctrl+Z` · Calculate checksum (CRC-32/CRC-64/SHA-1/SHA-256) · Diff · Create Folder
`F7` · Create File `Shift+F4` · Link... · Alternate Streams · Exit `Alt+F4`.

**Edit:** Select All `Shift+[Grey +]` · Deselect All · Invert Selection `[Grey *]` ·
Select... `[Grey +]` · Deselect... `[Grey -]` · Select by Type `Alt+[Grey +]` ·
Deselect by Type `Alt+[Grey -]`.

**View:** Large Icons `Ctrl+1` · Small Icons `Ctrl+2` · List `Ctrl+3` · Details `Ctrl+4` ·
Name `Ctrl+F3` · Type `Ctrl+F4` · Date `Ctrl+F5` · Size `Ctrl+F6` · Unsorted `Ctrl+F7` ·
Flat View · 2 Panels `F9` · Toolbars · Open Root Folder `\` · Up One Level `Backspace` ·
Folders History... `Alt+F12` · Refresh `Ctrl+R` · Auto Refresh.

**Favorites:** Add folder to Favorites as.
**Tools:** Options... · Benchmark.
**Help:** Contents... `F1` · About 7-Zip...

**Miscellaneous:** Tab (переключение панелей) · Insert (выбор) · Shift+F10 (shortcut menu) ·
RightCtrl+0..9 / Alt+0..9 (закладки) · Alt+F1 / Alt+F2 (адресная строка левой/правой
панели) · Alt+Up / Alt+Left,Right · Ctrl+C (имя в буфер).

> Команды-id из RT_MENU (справочно): File 540–559, CRC 102–105, Edit 600–605,
> View 700–737, Toolbars 750–752, Options 900, Contents 960.

## 6. Не извлечено / требует решения

- `Lang\ru.txt` (~88 файлов локализации в `C:\Program Files\7-Zip\Lang\`) — скопировать в
  `resources/` для локализации (Phase 8).
- Тулчейн RED OS (`gcc-c++`, `cmake`, `qt5-qtbase-devel`, `rpm-build`) — есть в репозитории
  `updates` (проверено `dnf info`, 2026-12-11); установка на VM требует sudo-пароль (Phase 1).
- RPM `Requires`: runtime Qt5 — `qt5-qtbase-5.15.18-2.red80` (установлен), бэкенд — `7zip`
  (установлен, 7zz 25.01); devel — `qt5-qtbase-devel-5.15.18` (в репозитории).