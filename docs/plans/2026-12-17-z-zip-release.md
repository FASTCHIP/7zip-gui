# Z-ZIP — подготовка релиза после переименования

Статус: **в работе (подготовка, без публикации)**. Дата: 17.12.2026.
Основание: планы `2026-12-14_221818-redos8-features.md` (F1–F5) и
`2026-12-16-windows-x64.md` (W0–W3) закрыты; проект переименован в **Z-ZIP**
(`z-zip`) и получил палитру/иконку PTSR (коммит `1adeaeb`).

## Границы

- Не публиковать GitHub-релиз, теги и пакеты без отдельного разрешения.
- Удалённый репозиторий переименован в `FASTCHIP/z-zip` 18.12.2026; старые ссылки `FASTCHIP/7zip-gui` перенаправляются GitHub.
- Номер следующего релиза не назначен; текущая версия в дереве — `1.2.0`.

## Чек-лист

- [x] Переименование приложения, пакета, установщика, RPM-спеки, desktop, контекстного меню, путей и настроек в `z-zip`.
- [x] Иконка в стиле PTSR (`deploy/z-zip.svg`, PNG 32/48/256, ICO 16–256, ресурс `z-zip.exe`) и палитра PTSR в `src/theme.cpp`.
- [x] Windows: standalone 195 файлов с app-local VC++/UCRT, шрифтами, help и лицензиями; установщик `z-zip-1.2.0-x64-setup.exe`; `windows_standalone` 13/13, `windows_installer` PASS/UNINSTALL PASS.
- [x] Windows GUI/worker после переименования: smoke, jobs, compare, worker smoke, worker safety 19/19.
- [x] Linux/РЕД ОС 8: чистая сборка с новыми именами, `ctest` 23/23 (включая `menus.py` для `z-zip-*.desktop`).
- [x] RPM-миграция имени: `Provides: 7zip-gui`, `Obsoletes: 7zip-gui <= %{version}` в `packaging/rpm/z-zip.spec`.
- [x] Версия релиза оставлена `1.2.0`; identity в CMake/RPM/guest/README проверена (`release_identity.py` PASS).
- [x] Собран Linux-комплект в чистом дереве: `z-zip-1.2.0-1.red80.x86_64.rpm`, `z-zip-1.2.0-x86_64.AppImage`, `z-zip-1.2.0-sources.tar.gz`; проверены пути `z-zip`/`libexec/z-zip`/`share/z-zip`, лицензии, worker из RPM и AppDir, миграция `7zip-gui 1.2.0 → z-zip 1.2.0` через `Obsoletes`; `qt_payload.py` PASS; комплект в `E:/hermes/7zip-releases/z-zip-1.2.0/dist`.
- [ ] Обновить снимки экрана README под Z-ZIP (раздел загрузок уже обновлён, включая установщик Windows).
- [ ] Проверить установщик и standalone на чистой Windows 11 x64 без Build Tools/VC++ Redistributable; подпись — отдельное решение.
- [ ] Слить ветки в `main` и публиковать только по явному разрешению.

## Ближайшая конкретная операция

Выбрать версию релиза (оставить `1.2.0` или поднять до `1.3.0`) и разрешить сборку Linux-комплекта в изолированной копии на РЕД ОС 8; для AppImage нужен локальный `third_party/runtime-x86_64`, для `packaging/sources.py` — все три закреплённых tar.gz Qt (`qtbase`, `qtsvg`, `qtwayland`).
