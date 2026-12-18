# Z-ZIP — подготовка релиза после переименования

Статус: **опубликовано (18.12.2026)**; чистая Windows 11 проверена; добавлены ISO 9660/Joliet и действия архивов в меню Проводника. Текущая версия — `1.5.0` (тег `v1.5.0`, коммит `9919eec`; опубликовано 18.12.2026); новые доработки и сборки получают новый номер версии/тег. Добавлены конвертация архивов, Rock Ridge в ISO и единые меню Linux. Подпись пакетов и современное меню Windows 11 исключены из плана по решению пользователя 18.12.2026 (сертификат и ключ не делать). Остаются UDF/загрузочные ISO, конвертация зашифрованных/многотомных архивов, три UI-профиля, CI и проверки. Дата: 17.12.2026.
Основание: планы `2026-12-14_221818-redos8-features.md` (F1–F5) и
`2026-12-16-windows-x64.md` (W0–W3) закрыты; проект переименован в **Z-ZIP**
(`z-zip`) и получил палитру/иконку PTSR (коммит `1adeaeb`).

## Границы

- Публикация выполнена по явному разрешению 18.12.2026: репозиторий `FASTCHIP/z-zip`, теги `v1.2.0-z-zip` и `v1.2.0-z-zip-2`.
- Удалённый репозиторий переименован в `FASTCHIP/z-zip` 18.12.2026; старые ссылки `FASTCHIP/7zip-gui` перенаправляются GitHub.
- Версия в дереве — `1.4.1`; номер версии и тег меняются при каждой новой доработке/сборке (не переиздавать один номер).

## Чек-лист

- [x] Переименование приложения, пакета, установщика, RPM-спеки, desktop, контекстного меню, путей и настроек в `z-zip`.
- [x] Иконка в стиле PTSR (`deploy/z-zip.svg`, PNG 32/48/256, ICO 16–256, ресурс `z-zip.exe`) и палитра PTSR в `src/theme.cpp`.
- [x] Windows: standalone 195 файлов с app-local VC++/UCRT, шрифтами, help и лицензиями; установщик `z-zip-1.2.0-x64-setup.exe`; `windows_standalone` 13/13, `windows_installer` PASS/UNINSTALL PASS.
- [x] Windows GUI/worker после переименования: smoke, jobs, compare, worker smoke, worker safety 19/19.
- [x] Linux/РЕД ОС 8: чистая сборка с новыми именами, `ctest` 23/23 (включая `menus.py` для `z-zip-*.desktop`).
- [x] RPM-миграция имени: `Provides: 7zip-gui`, `Obsoletes: 7zip-gui <= %{version}` в `packaging/rpm/z-zip.spec`.
- [x] Версия `1.2.0` была оставлена для первого релиза; 18.12.2026 версия поднята до `1.3.0` для ISO/меню Проводника; identity в CMake/RPM/guest/README проверена (`release_identity.py` PASS; `1.3.0-1.red80`).
- [x] Собран Linux-комплект в чистом дереве: `z-zip-1.2.0-1.red80.x86_64.rpm`, `z-zip-1.2.0-x86_64.AppImage`, `z-zip-1.2.0-sources.tar.gz`; проверены пути `z-zip`/`libexec/z-zip`/`share/z-zip`, лицензии, worker из RPM и AppDir, миграция `7zip-gui 1.2.0 → z-zip 1.2.0` через `Obsoletes`; `qt_payload.py` PASS; комплект в `E:/hermes/7zip-releases/z-zip-1.2.0/dist`.
- [x] Обновить снимки экрана README под Z-ZIP: `light.png`, `dark.png`, `search.png`, `editor.png`, `create.png` сняты в Z-ZIP 1.2.0 на РЕД ОС 8 (1280×640/720×440/780×490/750×666).
- [x] Проверить установщик и standalone на чистой Windows 11 x64 без Build Tools/VC++ Redistributable: Windows Sandbox 10.0.26100.8655, WDAGUtilityAccount, CL/Python отсутствуют, системных vcruntime140/msvcp140/concrt140 нет; standalone worker/GUI загрузили MSVCP140/VCRUNTIME140/VCRUNTIME140_1/Qt5 из своего bin; установщик /S, CLSID/обработчики, worker/GUI/интеграция, uninstaller — PASS. Подпись — отдельное решение (нужен сертификат).
- [x] Слить ветки в `main` и опубликовать: `main` обновлён, релиз `v1.2.0-z-zip` (Latest) и обновление `v1.2.0-z-zip-2`; ссылки README переведены на `/releases/latest`.

## Ближайшая конкретная операция

Комплект пересобран и опубликован (`v1.2.0-z-zip-2`, Latest), чистая Windows Sandbox проверена. Подпись и современное меню Windows 11 сняты с плана по решению пользователя 18.12.2026. В работе — UDF/большие и загрузочные ISO, конвертация зашифрованных и многотомных архивов, UI-профили, CI и закрытие проверок.
