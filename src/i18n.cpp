#include "i18n.h"

#include "settings.h"

#include <QApplication>
#include <QHash>
#include <QLocale>
#include <QTranslator>

namespace Sez7 {
namespace I18n {
namespace {

// Separator for tr(source, disambiguation) collision keys.
const QChar kDisambigSeparator(0x1F);

QString makeKey(const QString &source, const char *disambiguation) {
    if (!disambiguation || !*disambiguation)
        return source;
    return source + kDisambigSeparator + QString::fromUtf8(disambiguation);
}

// Russian dictionary: English tr() source -> Russian. Menu and command
// terminology follows the official 7-Zip 19.00 Russian language file
// (Lang/ru.txt). Strings missing here fall back to the English source.
const QHash<QString, QString> &ruSimple() {
    static const QHash<QString, QString> d = {
        // --- menu bar ---
        {QStringLiteral("&File"), QStringLiteral("&Файл")},
        {QStringLiteral("&Edit"), QStringLiteral("&Правка")},
        {QStringLiteral("&View"), QStringLiteral("&Вид")},
        {QStringLiteral("&Favorites"), QStringLiteral("&Избранное")},
        {QStringLiteral("&Tools"), QStringLiteral("С&ервис")},
        {QStringLiteral("&Help"), QStringLiteral("&Справка")},
        // --- File menu ---
        {QStringLiteral("&System"), QStringLiteral("&Система")},
        {QStringLiteral("&Open"), QStringLiteral("&Открыть")},
        {QStringLiteral("Open &Inside"), QStringLiteral("Открыть &внутри")},
        {QStringLiteral("Open Inside *"), QStringLiteral("Открыть внутри *")},
        {QStringLiteral("Open Inside #"), QStringLiteral("Открыть внутри #")},
        {QStringLiteral("Open O&utside"), QStringLiteral("Открыть снару&жи")},
        {QStringLiteral("&View\u001Fviewer"), QStringLiteral("Просмотр")},
        {QStringLiteral("&Edit\u001Feditor"), QStringLiteral("&Редактировать")},
        {QStringLiteral("Rena&me"), QStringLiteral("Переи&меновать")},
        {QStringLiteral("&Copy To..."), QStringLiteral("&Копировать в...")},
        {QStringLiteral("&Move To..."), QStringLiteral("&Переместить в...")},
        {QStringLiteral("&Delete"), QStringLiteral("&Удалить")},
        {QStringLiteral("&Split file..."), QStringLiteral("Ра&збить файл...")},
        {QStringLiteral("Com&bine files..."), QStringLiteral("О&бъединить файлы...")},
        {QStringLiteral("P&roperties"), QStringLiteral("Сво&йства")},
        {QStringLiteral("Comme&nt..."), QStringLiteral("Комме&нтарий...")},
        {QStringLiteral("Calculate checksum"), QStringLiteral("Контрольная сумма")},
        {QStringLiteral("Di&ff"), QStringLiteral("Сравнить")},
        {QStringLiteral("Create Folder"), QStringLiteral("Создать папку")},
        {QStringLiteral("Create File"), QStringLiteral("Создать файл")},
        {QStringLiteral("&Link..."), QStringLiteral("Ссылка...")},
        {QStringLiteral("&Alternate Streams"), QStringLiteral("&Альтернативные потоки")},
        {QStringLiteral("E&xit"), QStringLiteral("В&ыход")},
        // --- Edit menu ---
        {QStringLiteral("Select &All"), QStringLiteral("Выделить в&се")},
        {QStringLiteral("Deselect All"), QStringLiteral("Убрать выделение")},
        {QStringLiteral("&Invert Selection"), QStringLiteral("&Обратить выделение")},
        {QStringLiteral("Select..."), QStringLiteral("Выделить...")},
        {QStringLiteral("Deselect..."), QStringLiteral("Убрать выделение...")},
        {QStringLiteral("Select by Type"), QStringLiteral("Выделить по типу")},
        {QStringLiteral("Deselect by Type"), QStringLiteral("Убрать выделение по типу")},
        // --- View menu ---
        {QStringLiteral("Lar&ge Icons"), QStringLiteral("&Крупные значки")},
        {QStringLiteral("S&mall Icons"), QStringLiteral("&Мелкие значки")},
        {QStringLiteral("&List"), QStringLiteral("Спис&ок")},
        {QStringLiteral("&Details"), QStringLiteral("&Таблица")},
        {QStringLiteral("&Name"), QStringLiteral("Имя")},
        {QStringLiteral("&Type"), QStringLiteral("Тип")},
        {QStringLiteral("&Date"), QStringLiteral("Дата")},
        {QStringLiteral("&Size"), QStringLiteral("Размер")},
        {QStringLiteral("U&nsorted"), QStringLiteral("Без сортировки")},
        {QStringLiteral("Flat View"), QStringLiteral("Плоский режим")},
        {QStringLiteral("&2 Panels"), QStringLiteral("&2 Панели")},
        {QStringLiteral("Toolbars"), QStringLiteral("Панели инструментов")},
        {QStringLiteral("Archive Toolbar"), QStringLiteral("Панель кнопок архиватора")},
        {QStringLiteral("Standard Toolbar"), QStringLiteral("Стандартная панель кнопок")},
        {QStringLiteral("Large Buttons"), QStringLiteral("Большие кнопки")},
        {QStringLiteral("Show Buttons Text"), QStringLiteral("Надписи на кнопках")},
        {QStringLiteral("Open Root Folder"), QStringLiteral("Открыть корневую папку")},
        {QStringLiteral("Up One Level"), QStringLiteral("Переход на один уровень вверх")},
        {QStringLiteral("Folders History..."), QStringLiteral("История папок...")},
        {QStringLiteral("(empty)"), QStringLiteral("(пусто)")},
        {QStringLiteral("&Refresh"), QStringLiteral("О&бновить")},
        {QStringLiteral("Auto Refresh"), QStringLiteral("Автообновление")},
        // --- Favorites ---
        {QStringLiteral("&Add folder to Favorites as"),
         QStringLiteral("Добавить папку в &избранное как")},
        {QStringLiteral("Add to Favorites"), QStringLiteral("Добавить в избранное")},
        {QStringLiteral("Bookmark slot (0-9):"), QStringLiteral("Номер закладки (0-9):")},
        {QStringLiteral("Bookmark %1 saved"), QStringLiteral("Закладка %1 сохранена")},
        {QStringLiteral("Bookmark %1 is empty"), QStringLiteral("Закладка %1 пуста")},
        // --- Tools / Help ---
        {QStringLiteral("&Options..."), QStringLiteral("Настройки...")},
        {QStringLiteral("&Benchmark"), QStringLiteral("Тестирование производительности")},
        {QStringLiteral("&Contents"), QStringLiteral("&Оглавление")},
        {QStringLiteral("&About Z-ZIP..."), QStringLiteral("О &программе Z-ZIP...")},
        {QStringLiteral("Help: open start.htm from the 7-zip.chm"),
         QStringLiteral("Справка: откройте start.htm из 7-zip.chm")},
        {QStringLiteral("About Z-ZIP"),
         QStringLiteral("О программе Z-ZIP")},
        {QStringLiteral("Version %1"), QStringLiteral("Версия %1")},
        {QStringLiteral("Z-ZIP author:"), QStringLiteral("Автор Z-ZIP:")},
        {QStringLiteral("Original 7-Zip: Igor Pavlov"), QStringLiteral("Автор оригинального 7-Zip: Игорь Павлов")},
        {QStringLiteral("Source changed during operation."), QStringLiteral("Во время операции исходные данные изменились.")},
        {QStringLiteral("AES-256 password (optional):"), QStringLiteral("Пароль AES-256 (необязательно):")},
        {QStringLiteral("Skipped: %1"), QStringLiteral("Пропущено: %1")},
        {QStringLiteral("Name conflict"), QStringLiteral("Совпадение имён")},
        {QStringLiteral("Open"), QStringLiteral("Открыть")},
        {QStringLiteral("Apply to all"), QStringLiteral("Применить ко всем")},
        {QStringLiteral("Encrypted archive. Enter the password:"), QStringLiteral("Архив зашифрован. Введите пароль:")},
        {QStringLiteral("Confirm password:"), QStringLiteral("Повторите пароль:")},
        {QStringLiteral("Cannot read the archive. Check its integrity, volumes and password."), QStringLiteral("Не удалось прочитать архив. Проверьте целостность, наличие всех томов и пароль.")},
        {QStringLiteral("Encryption verification failed."), QStringLiteral("Не удалось подтвердить шифрование.")},
        {QStringLiteral("Cannot replace a directory, link or source file."), QStringLiteral("Нельзя заменить папку, ссылку или исходный файл.")},
        {QStringLiteral("Passwords do not match"), QStringLiteral("Пароли не совпадают")},
        {QStringLiteral("Operation not completed"), QStringLiteral("Операция не завершена")},
        {QStringLiteral("Extraction limit exceeded or insufficient free space."), QStringLiteral("Превышен лимит распаковки или недостаточно места.")},
        {QStringLiteral("Wait for the operation or cancel it first."), QStringLiteral("Дождитесь окончания операции или отмените её.")},
        {QStringLiteral("Auto-rename"), QStringLiteral("Переименовать автоматически")},
        {QStringLiteral("Use .7z or .zip"), QStringLiteral("Укажите расширение .7z или .zip")},
        {QStringLiteral("Unpacked size mismatch."), QStringLiteral("Размер после распаковки не совпадает с заявленным.")},
        {QStringLiteral("Skip"), QStringLiteral("Пропустить")},
        {QStringLiteral("Replace"), QStringLiteral("Заменить")},
        {QStringLiteral("Open in default application"),QStringLiteral("Открыть в приложении по умолчанию")},
        {QStringLiteral("Open containing folder"),QStringLiteral("Открыть содержащую папку")},
        {QStringLiteral("File masks separated by ;"),QStringLiteral("Маски файлов через ;")},
        {QStringLiteral("Compare with"),QStringLiteral("Сравнить с")},
        {QStringLiteral("Link type:"),QStringLiteral("Тип ссылки:")},
        {QStringLiteral("Symbolic link"),QStringLiteral("Символическая ссылка")},
        {QStringLiteral("Hard link"),QStringLiteral("Жёсткая ссылка")},
        {QStringLiteral("Cannot create link. Check the name and filesystem."),QStringLiteral("Не удалось создать ссылку. Проверьте имя и файловую систему.")},
        {QStringLiteral("Attributes unavailable"),QStringLiteral("Не удалось прочитать или изменить атрибуты.")},
        {QStringLiteral("Linux extended attributes (not NTFS streams)"),QStringLiteral("Расширенные атрибуты Linux (не потоки NTFS)")},
        {QStringLiteral("Linux extended attributes are not available on Windows."),QStringLiteral("Расширенные атрибуты Linux недоступны в Windows.")},
        {QStringLiteral("Adds a Z-ZIP submenu to the Explorer context menu for files, folders and drives. Changes apply only to the current user."),QStringLiteral("Добавляет подменю Z-ZIP в контекстное меню Проводника для файлов, папок и дисков. Изменения действуют только для текущего пользователя.")},
        {QStringLiteral("Context menu in Explorer"),QStringLiteral("Контекстное меню в Проводнике")},
        {QStringLiteral("Could not update the Explorer context menu."),QStringLiteral("Не удалось обновить контекстное меню Проводника.")},
        {QStringLiteral("Part size (MiB):"),QStringLiteral("Размер части (МиБ):")},
        {QStringLiteral("Select the first part (.001)."),QStringLiteral("Выберите первую часть (.001).")},
        {QStringLiteral("Missing or inconsistent parts."),QStringLiteral("Пропущена часть или не совпадают размеры частей.")},
        {QStringLiteral("Output already exists. Choose another folder."),QStringLiteral("Результат уже существует. Выберите другую папку.")},
        {QStringLiteral("Files are identical."),QStringLiteral("Содержимое файлов совпадает.")},
        {QStringLiteral("First differing byte (offset): %1"),QStringLiteral("Смещение первого различающегося байта: %1")},
        {QStringLiteral("Extended attributes"),QStringLiteral("Расширенные атрибуты")},
        {QStringLiteral("Licenses"),QStringLiteral("Лицензии")},
        {QStringLiteral("Format:"),QStringLiteral("Формат:")},
        {QStringLiteral("Method:"),QStringLiteral("Метод:")},
        {QStringLiteral("Compression level:"),QStringLiteral("Уровень сжатия:")},
        {QStringLiteral("Threads:"),QStringLiteral("Число потоков:")},
        {QStringLiteral("Dictionary (MiB, 0 = auto):"),QStringLiteral("Словарь (МиБ, 0 — авто):")},
        {QStringLiteral("Volume size (MiB):"),QStringLiteral("Размер тома (МиБ):")},
        {QStringLiteral("Add to archive…"),QStringLiteral("Добавить к архиву…")},
        {QStringLiteral("Quick compress to 7z"),QStringLiteral("Быстро сжать в 7z")},
        {QStringLiteral("Quick compress to ZIP"),QStringLiteral("Быстро сжать в ZIP")},
        {QStringLiteral("Split archive into volumes…"),QStringLiteral("Создать многотомный архив…")},
        {QStringLiteral("Split file without compression…"),QStringLiteral("Разделить файл без сжатия…")},
        {QStringLiteral("Combine parts (.001)…"),QStringLiteral("Объединить части (.001)…")},
        {QStringLiteral("Custom"),QStringLiteral("Свой размер")},
        {QStringLiteral("Output folder"),QStringLiteral("Папка назначения")},
        {QStringLiteral("Split into volumes (MiB):"),QStringLiteral("Разбить на тома (МиБ):")},
        {QStringLiteral("0 — Store"),QStringLiteral("0 — Без сжатия")},
        {QStringLiteral("1 — Fastest"),QStringLiteral("1 — Скоростной")},
        {QStringLiteral("3 — Fast"),QStringLiteral("3 — Быстрый")},
        {QStringLiteral("5 — Normal"),QStringLiteral("5 — Нормальный")},
        {QStringLiteral("7 — Maximum"),QStringLiteral("7 — Максимальный")},
        {QStringLiteral("9 — Ultra"),QStringLiteral("9 — Ультра")},
        {QStringLiteral(" MiB"),QStringLiteral(" МиБ")},
        {QStringLiteral("Preview"),QStringLiteral("Просмотр")},
        {QStringLiteral("Only the first 64 KiB are shown."),QStringLiteral("Показаны только первые 64 КиБ.")},
        {QStringLiteral("Preview limit: 1 MiB. Extract the file to open it."),QStringLiteral("Лимит просмотра — 1 МиБ. Распакуйте файл, чтобы открыть его.")},
        {QStringLiteral("Only ordinary, unencrypted, single-volume 7z and ZIP archives can be changed."),QStringLiteral("Можно изменять только обычные однотомные архивы 7z и ZIP без шифрования.")},
        {QStringLiteral("Remove the selected items from %1?"),QStringLiteral("Удалить выбранные объекты из архива «%1»?")},
        {QStringLiteral("Add files to archive"),QStringLiteral("Добавить файлы в архив")},
        {QStringLiteral("Discard unsaved changes?"),QStringLiteral("Отменить несохранённые изменения?")},
        {QStringLiteral("Only UTF-8 text with consistent line endings can be edited."),QStringLiteral("Редактировать можно только текст UTF-8 с одинаковыми окончаниями строк.")},
        {QStringLiteral("Edit in archive"),QStringLiteral("Редактирование в архиве")},
        {QStringLiteral("Save to archive"),QStringLiteral("Сохранить в архиве")},
        {QStringLiteral("Text must fit within 1 MiB."),QStringLiteral("Текст не должен превышать 1 МиБ.")},
        // --- built-in editor find / replace ---
        {QStringLiteral("Find"),QStringLiteral("Найти")},
        {QStringLiteral("Replace with"),QStringLiteral("Заменить на")},
        {QStringLiteral("Next"),QStringLiteral("Далее")},
        {QStringLiteral("Previous"),QStringLiteral("Назад")},
        {QStringLiteral("Replace All"),QStringLiteral("Заменить все")},
        {QStringLiteral("Case sensitive"),QStringLiteral("Учитывать регистр")},
        {QStringLiteral("No matches"),QStringLiteral("Совпадений нет")},
        {QStringLiteral("%1 of %2"),QStringLiteral("%1 из %2")},
        {QStringLiteral("Enter the text to find."),QStringLiteral("Введите искомый текст.")},
        {QStringLiteral("Replace all matches (%1)?"),QStringLiteral("Заменить все совпадения: %1?")},
        {QStringLiteral("Replace cancelled"),QStringLiteral("Замена отменена")},
        {QStringLiteral("Replacements: %1"),QStringLiteral("Замен: %1")},
        {QStringLiteral("Updating archive"),QStringLiteral("Обновление архива")},
        {QStringLiteral("This archive cannot be changed safely. Extract it to a new folder instead."),QStringLiteral("Безопасное изменение архива невозможно. Распакуйте его в новую папку.")},
        {QStringLiteral("Verification failed. The original archive was not replaced."),QStringLiteral("Проверка не пройдена. Исходный архив не заменён.")},
        {QStringLiteral("Use F5 to extract these files."),QStringLiteral("Для извлечения этих файлов нажмите F5.")},
        {QStringLiteral("Hold the mouse button until the file is ready, or use F5."),QStringLiteral("Удерживайте кнопку мыши до подготовки файла или нажмите F5.")},
        {QStringLiteral("Rename"),QStringLiteral("Переименовать")},
        {QStringLiteral("Profile:"),QStringLiteral("Профиль:")},
        {QStringLiteral("Save as…"),QStringLiteral("Сохранить как…")},
        {QStringLiteral("Remove"),QStringLiteral("Удалить")},
        {QStringLiteral("Last used"),QStringLiteral("Последние настройки")},
        {QStringLiteral("Fast"),QStringLiteral("Быстрый")},
        {QStringLiteral("Standard"),QStringLiteral("Стандартный")},
        {QStringLiteral("Maximum"),QStringLiteral("Максимальный")},
        {QStringLiteral("Save profile"),QStringLiteral("Сохранить профиль")},
        {QStringLiteral("Profile name:"),QStringLiteral("Название профиля:")},
        {QStringLiteral("Choose a unique profile name (1–60 characters, up to 64 profiles)."),QStringLiteral("Введите уникальное название (1–60 символов, до 64 профилей).")},
        {QStringLiteral("Remove this profile?"),QStringLiteral("Удалить этот профиль?")},
        {QStringLiteral("Visible buttons"),QStringLiteral("Отображаемые кнопки")},
        {QStringLiteral("Recent archives"),QStringLiteral("Недавние архивы")},
        {QStringLiteral("Remember between sessions"),QStringLiteral("Сохранять историю после закрытия")},
        {QStringLiteral("Clear archive history"),QStringLiteral("Очистить историю архивов")},
        {QStringLiteral("Select local files first."),QStringLiteral("Сначала выберите локальные файлы.")},
        {QStringLiteral("Archive properties"),QStringLiteral("Свойства архива")},
        {QStringLiteral("Files / folders:"),QStringLiteral("Файлов / папок:")},
        {QStringLiteral("Packed size:"),QStringLiteral("Размер архива:")},
        {QStringLiteral("Unpacked size:"),QStringLiteral("Размер без сжатия:")},
        {QStringLiteral("Packed / original:"),QStringLiteral("Размер архива / исходный:")},
        {QStringLiteral("Encrypted files:"),QStringLiteral("Зашифровано файлов:")},
        {QStringLiteral("Volumes:"),QStringLiteral("Томов:")},
        {QStringLiteral("Invalid or oversized image. Extract the file to open it."),QStringLiteral("Изображение повреждено, слишком велико или не поддерживается. Распакуйте файл для открытия.")},
        {QStringLiteral("Image preview limit: 8 MiB."),QStringLiteral("Лимит просмотра изображений — 8 МиБ.")},
        {QStringLiteral("Pause"),QStringLiteral("Пауза")},
        {QStringLiteral("Resume"),QStringLiteral("Продолжить")},
        {QStringLiteral("Queued"),QStringLiteral("В очереди")},
        {QStringLiteral("Paused"),QStringLiteral("Приостановлено")},
        {QStringLiteral("Running"),QStringLiteral("Выполняется")},
        {QStringLiteral("%1 MiB/s"),QStringLiteral("%1 МиБ/с")},
        {QStringLiteral("Remaining: %1"),QStringLiteral("Осталось: %1")},
        {QStringLiteral("Waiting for confirmation"),QStringLiteral("Ожидание подтверждения")},
        {QStringLiteral("Completed"),QStringLiteral("Завершено")},
        {QStringLiteral("Cancelled"),QStringLiteral("Отменено")},
        {QStringLiteral("Not completed"),QStringLiteral("Не завершено")},
        {QStringLiteral("Operations"),QStringLiteral("Операции")},
        {QStringLiteral("Clear finished"),QStringLiteral("Убрать завершённые")},
        {QStringLiteral("Background"),QStringLiteral("В фон")},
        {QStringLiteral("Active: %1    Queued: %2"),QStringLiteral("Активных: %1    В очереди: %2")},
        {QStringLiteral("Edit externally…"),QStringLiteral("Во внешнем редакторе…")},
        {QStringLiteral("External editor"),QStringLiteral("Внешний редактор")},
        {QStringLiteral("Select a file inside an archive."),QStringLiteral("Выберите файл внутри архива.")},
        {QStringLiteral("External editing limit: 4 MiB."),QStringLiteral("Для внешнего редактирования доступны файлы до 4 МиБ.")},
        {QStringLiteral("Unsupported document or no suitable editor installed. Use F5 to extract it."),QStringLiteral("Формат не поддерживается или нет подходящего редактора. Нажмите F5 для извлечения.")},
        {QStringLiteral("Open a temporary copy of %1 with %2? Only open documents you trust."),QStringLiteral("Открыть временную копию «%1» в %2? Открывайте только документы из доверенных источников.")},
        {QStringLiteral("Could not start the editor."),QStringLiteral("Не удалось запустить редактор.")},
        {QStringLiteral("Cannot read the temporary copy."),QStringLiteral("Не удалось прочитать временную копию.")},
        {QStringLiteral("Save and close the document in the editor. Then click Save to archive. Closing this dialog deletes the temporary copy."),QStringLiteral("Сохраните и закройте документ в редакторе. Затем нажмите «Сохранить в архиве». При закрытии этого окна временная копия удаляется.")},
        {QStringLiteral("No changes saved by the editor yet."),QStringLiteral("Редактор пока не сохранил изменений.")},
        {QStringLiteral("Desktop integration…"),QStringLiteral("Интеграция с системой…")},
        {QStringLiteral("Desktop integration"),QStringLiteral("Интеграция с системой")},
        {QStringLiteral("Context menu"),QStringLiteral("Контекстное меню")},
        {QStringLiteral("Show Z-ZIP commands"),QStringLiteral("Показывать команды Z-ZIP")},
        {QStringLiteral("Show the target file or folder name"),QStringLiteral("Показывать имя создаваемого архива или папки")},
        {QStringLiteral("Commands"),QStringLiteral("Команды")},
        {QStringLiteral("Enable all commands"),QStringLiteral("Включить все команды")},
        {QStringLiteral("Reopen the menu in Caja, Nemo, Nautilus, Thunar or Dolphin. Only applicable commands will appear."),QStringLiteral("Откройте меню заново в Caja, Nemo, Nautilus, Thunar или Dolphin. Отображаются только команды, доступные для выбранных файлов.")},
        {QStringLiteral("Menu options are shared with the RPM. The portable version does not install system extensions."),QStringLiteral("Настройки меню общие с RPM. Переносная версия не устанавливает расширения файловых менеджеров.")},
        {QStringLiteral("File associations"),QStringLiteral("Ассоциации файлов")},
        {QStringLiteral("Check a format to use Z-ZIP by default for this user. Uncheck an override to restore the previous choice."),QStringLiteral("Отметьте форматы, которые нужно открывать в Z-ZIP. Снимите отметку, чтобы вернуть предыдущую программу. Изменения касаются только вашего пользователя.")},
        {QStringLiteral("Install the RPM with its desktop entry and GIO to change associations. No application defaults were changed."),QStringLiteral("Для настройки ассоциаций нужны RPM с ярлыком приложения и GIO. Программы по умолчанию не изменены.")},
        {QStringLiteral("Format"),QStringLiteral("Формат")},
        {QStringLiteral("Current default"),QStringLiteral("Открывать в")},
        {QStringLiteral("MIME type"),QStringLiteral("Тип MIME")},
        {QStringLiteral("Settings could not be verified. Reopen this dialog and check the current desktop defaults."),QStringLiteral("Не удалось проверить настройки. Откройте окно заново и проверьте приложения по умолчанию.")},
        {QStringLiteral("Extraction and testing limits"),QStringLiteral("Ограничения распаковки и проверки")},
        {QStringLiteral("Unpacked data (GiB):"),QStringLiteral("Размер без сжатия (ГиБ):")},
        {QStringLiteral("Files and folders:"),QStringLiteral("Файлов и папок:")},
        {QStringLiteral("Free space reserve (MiB):"),QStringLiteral("Резерв на диске (МиБ):")},
        {QStringLiteral("Restore safe defaults"),QStringLiteral("Восстановить безопасные значения")},
        {QStringLiteral("Raise limits only for trusted archives. Editing, preview and drag-and-drop have separate limits."),QStringLiteral("Повышайте лимиты только для доверенных архивов. Для редактирования, просмотра и перетаскивания действуют отдельные ограничения.")},
        {QStringLiteral("Cannot create a private working directory next to the archive."),QStringLiteral("Не удалось создать временную папку рядом с архивом.")},
        {QStringLiteral("The operation stopped unexpectedly. Check the destination before retrying."),QStringLiteral("Операция аварийно завершилась. Перед повтором проверьте папку назначения.")},
        {QStringLiteral("Search in archive…"),QStringLiteral("Поиск в архиве…")},
        {QStringLiteral("Search in archive"),QStringLiteral("Поиск в архиве")},
        {QStringLiteral("&Query:"),QStringLiteral("&Запрос:")},
        {QStringLiteral("Query"),QStringLiteral("Запрос")},
        {QStringLiteral("Text to find in member names"),QStringLiteral("Часть имени или пути в архиве")},
        {QStringLiteral("UTF-8 text to find"),QStringLiteral("Текст для поиска в файлах UTF-8")},
        {QStringLiteral("UTF-8 files up to 1 MiB. Archive contents up to 64 MiB."),QStringLiteral("Файлы UTF-8 до 1 МиБ. Общий объём данных в архиве — до 64 МиБ.")},
        {QStringLiteral("&Search"),QStringLiteral("&Найти")},
        {QStringLiteral("Search file &contents"),QStringLiteral("Искать в &содержимом файлов")},
        {QStringLiteral("&Wildcards (* and ?)"),QStringLiteral("&Шаблоны (* и ?)")},
        {QStringLiteral("Match whole member names: * stands for any run of characters, "
                            "? for exactly one. Neither crosses a directory separator."),
         QStringLiteral("* заменяет любые символы, ? — ровно один символ внутри имени. "
                         "Ни один из них не переходит через разделитель каталогов.")},
        {QStringLiteral("Name pattern with * and ?"),QStringLiteral("Шаблон имени с * и ?")},
        {QStringLiteral("Wildcards match whole member names only."),
         QStringLiteral("Шаблоны сравнивают с именами элементов архива целиком.")},
        {QStringLiteral("&Match case"),QStringLiteral("Учитывать &регистр")},
        {QStringLiteral("Close"),QStringLiteral("Закрыть")},
        {QStringLiteral("Search results"),QStringLiteral("Результаты поиска")},
        {QStringLiteral("Press Enter to locate the item in the archive."),QStringLiteral("Нажмите Enter в списке результатов, чтобы перейти к файлу или папке в архиве.")},
        {QStringLiteral("Enter a search query."),QStringLiteral("Введите текст для поиска.")},
        {QStringLiteral("Searching..."),QStringLiteral("Идёт поиск…")},
        {QStringLiteral("No matches."),QStringLiteral("Ничего не найдено.")},
        {QStringLiteral("Matches: %1"),QStringLiteral("Найдено: %1")},
        {QStringLiteral("Results truncated."),QStringLiteral("Показаны первые 1000 совпадений.")},
        {QStringLiteral("Show more"),QStringLiteral("Показать ещё")},
        {QStringLiteral("Search stopped. Run the search again."),QStringLiteral("Поиск остановлен. Запустите его заново.")},
        {QStringLiteral("Some entries were too large, linked, binary or not UTF-8."),QStringLiteral("Пропущены слишком большие файлы, ссылки, двоичные данные или текст не в UTF-8.")},
        {QStringLiteral("Folder"),QStringLiteral("Папка")},
        {QStringLiteral("Open an archive first."),QStringLiteral("Сначала откройте архив.")},
        {QStringLiteral("Recover ZIP to a copy…"),QStringLiteral("Восстановить ZIP в новый файл…")},
        {QStringLiteral("Select damaged ZIP"),QStringLiteral("Выберите повреждённый архив ZIP")},
        {QStringLiteral("Output already exists. Choose a new name."),QStringLiteral("Файл уже существует. Выберите другое имя.")},
        {QStringLiteral("A ZIP record is incomplete. No copy was created."),QStringLiteral("Запись ZIP обрывается. Копия не создана.")},
        {QStringLiteral("Incorrect password or damaged archive."),QStringLiteral("Неверный пароль или архив повреждён.")},
        {QStringLiteral("ZIP directory intact or recovery unsupported. No copy was created."),QStringLiteral("Каталог ZIP исправен или восстановление такого архива не поддерживается. Копия не создана.")},
        {QStringLiteral("Recovered entries: %1\nNew ZIP: %2"),QStringLiteral("Восстановлено записей: %1\nНовый архив ZIP: %2")},
        {QStringLiteral("Change archive password…"),QStringLiteral("Изменить пароль архива…")},
        {QStringLiteral("Confirm encrypted update"),QStringLiteral("Подтвердите изменение архива")},
        {QStringLiteral("Passwords for nested archives"),QStringLiteral("Пароли вложенных архивов")},
        {QStringLiteral("Outer archive — %1"),QStringLiteral("Внешний архив — %1")},
        {QStringLiteral("Nested archive %1 — %2"),QStringLiteral("Вложенный архив %1 — %2")},
        {QStringLiteral("Editable archive — %1"),QStringLiteral("Редактируемый архив — %1")},
        {QStringLiteral("Same password for every level"),QStringLiteral("Один пароль для всех уровней")},
        {QStringLiteral("Leave a level empty if it is not encrypted. Each password is used only for its own level."),QStringLiteral("Оставьте уровень пустым, если он не зашифрован. Пароль каждого уровня применяется только к нему.")},
        {QStringLiteral("Current password:"),QStringLiteral("Текущий пароль:")},
        {QStringLiteral("New password:"),QStringLiteral("Новый пароль:")},
        {QStringLiteral("Confirm new password:"),QStringLiteral("Повторите пароль:")},
        {QStringLiteral("Repacking uses temporary unencrypted files. Use a trusted local disk and keep a backup."),QStringLiteral("При перепаковке возможны временные файлы без шифрования. Используйте защищённый диск и сохраните резервную копию.")},
        {QStringLiteral("Use F4 for encrypted files."),QStringLiteral("Для редактирования зашифрованных файлов используйте F4.")},
        {QStringLiteral("Open an encrypted 7z or ZIP archive first."),QStringLiteral("Сначала откройте зашифрованный архив 7z или ZIP.")},
        {QStringLiteral("Archive password changed."),QStringLiteral("Пароль архива изменён.")},
        {QStringLiteral("Copy report"),QStringLiteral("Копировать отчёт")},
        {QStringLiteral("Select one or more local files."),QStringLiteral("Выберите один или несколько локальных файлов.")},
        {QStringLiteral("%1 · Files: %2"),QStringLiteral("%1 · Файлов: %2")},
        {QStringLiteral("File"),QStringLiteral("Файл")},
        {QStringLiteral("Bytes"),QStringLiteral("Байт")},
        {QStringLiteral(" KiB"),QStringLiteral(" КиБ")},
        {QStringLiteral("Maximum dictionary:"),QStringLiteral("Максимальный словарь:")},
        {QStringLiteral("Start"),QStringLiteral("Запустить")},
        {QStringLiteral("One LZMA pass. Pause or stop it in Operations (Ctrl+J)."),QStringLiteral("Один проход LZMA. Пауза и отмена доступны в окне операций (Ctrl+J).")},
        {QStringLiteral("Reduce dictionary size or thread count. Benchmark budget: 2 GiB."),QStringLiteral("Уменьшите словарь или число потоков. Лимит теста — 2 ГиБ.")},
        {QStringLiteral("%1 MIPS  ·  CPU %2%  ·  Threads: %3  ·  Memory: %4 MiB"),QStringLiteral("%1 MIPS  ·  ЦП %2%  ·  Потоков: %3  ·  Память: %4 МиБ")},
        {QStringLiteral("Results"),QStringLiteral("Результаты")},
        {QStringLiteral("Dict. KiB"),QStringLiteral("Словарь\nКиБ")},
        {QStringLiteral("Pack KiB/s"),QStringLiteral("Сжатие\nКиБ/с")},
        {QStringLiteral("CPU %"),QStringLiteral("ЦП %")},
        {QStringLiteral("Pack MIPS"),QStringLiteral("Сжатие\nMIPS")},
        {QStringLiteral("Unpack KiB/s"),QStringLiteral("Распаковка\nКиБ/с")},
        {QStringLiteral("Unpack MIPS"),QStringLiteral("Распаковка\nMIPS")},
        {QStringLiteral("Compressing: %1 MIPS"),QStringLiteral("Сжатие: %1 MIPS")},
        {QStringLiteral("Decompressing: %1 MIPS"),QStringLiteral("Распаковка: %1 MIPS")},
        {QStringLiteral("Engine output"),QStringLiteral("Вывод 7-Zip")},
        {QStringLiteral("Add: %1   Replace: %2   Remove: %3   Skip: %4"),QStringLiteral("Добавить: %1   Заменить: %2   Удалить: %3   Пропустить: %4")},
        {QStringLiteral("Removed from the archive only:"),QStringLiteral("Только из архива будут удалены:")},
        {QStringLiteral("Confirm archive update"),QStringLiteral("Подтверждение обновления архива")},
        {QStringLiteral("Apply the verified changes?"),QStringLiteral("Применить проверенные изменения?")},
        {QStringLiteral("No newer or missing files. The archive was not changed."),QStringLiteral("Новых файлов нет. Архив не изменён.")},
        {QStringLiteral("Open an unencrypted single-volume ZIP or 7z archive first."),QStringLiteral("Сначала откройте однотомный ZIP или 7z без пароля.")},
        {QStringLiteral("Update archive from disk…"),QStringLiteral("Обновить архив с диска…")},
        {QStringLiteral("Add new files and update older copies"),QStringLiteral("Добавить новые и обновить устаревшие")},
        {QStringLiteral("Add and replace matching files"),QStringLiteral("Добавить и заменить совпадающие файлы")},
        {QStringLiteral("Synchronize one folder"),QStringLiteral("Синхронизировать одну папку")},
        {QStringLiteral("Mode:"),QStringLiteral("Режим:")},
        {QStringLiteral("Select a folder instead of files"),QStringLiteral("Выбрать папку вместо отдельных файлов")},
        {QStringLiteral("Files with an equal or older modification time are skipped. No entries are deleted."),QStringLiteral("Пропускать файлы, если их версия в архиве такая же по времени или новее. Ничего не удалять.")},
        {QStringLiteral("Matching files are replaced regardless of modification time. Other entries are kept."),QStringLiteral("Заменять одноимённые файлы независимо от времени изменения. Другие файлы сохраняются.")},
        {QStringLiteral("Only the matching folder in the archive will mirror the disk folder. Entries absent on disk will be removed after confirmation."),QStringLiteral("Обновится только одноимённая папка в архиве. После подтверждения из неё будут удалены файлы, которых нет на диске.")},
        {QStringLiteral("Select…"),QStringLiteral("Выбрать…")},
        {QStringLiteral("Select folder"),QStringLiteral("Выберите папку")},
        {QStringLiteral("Automatic"),QStringLiteral("Автоматически")},
        {QStringLiteral("Non-solid"),QStringLiteral("Без объединения в блоки")},
        {QStringLiteral("Standard archive"),QStringLiteral("Обычный архив")},
        {QStringLiteral("Solid block:"),QStringLiteral("Размер непрерывного блока:")},
        {QStringLiteral("Self-extracting (SFX):"),QStringLiteral("Самораспаковывающийся (SFX):")},
        {QStringLiteral("Estimated codec memory, not a limit. Actual use depends on the input."),QStringLiteral("Оценка памяти кодека, а не лимит. Реальный расход зависит от данных.")},
        {QStringLiteral("Estimated memory:"),QStringLiteral("Оценка памяти:")},
        {QStringLiteral("Encrypt file names (7z)"),QStringLiteral("Шифровать имена файлов (7z)")},
        {QStringLiteral("Show password"),QStringLiteral("Показать пароль")},
        {QStringLiteral("Not available for this codec"),QStringLiteral("Для этого кодека нет оценки")},
        {QStringLiteral("Pack: ~%1 MiB   ·   Unpack: ~%2 MiB"),QStringLiteral("Сжатие: ≈%1 МиБ  ·  Распаковка: ≈%2 МиБ")},
        {QStringLiteral("7z console extractor. No automatic launch of files. Not available for split volumes or BZip2."),QStringLiteral("Консольная распаковка 7z без автозапуска файлов. Недоступна для томов и BZip2.")},
        {QStringLiteral("ZIP encrypts data, not file names."),QStringLiteral("В ZIP шифруются данные, но не имена файлов.")},
        {QStringLiteral("Encryption"),QStringLiteral("Шифрование")},
        {QStringLiteral("File names will be visible without a password. Continue?"),QStringLiteral("Имена файлов будут видны без пароля. Продолжить?")},
        {QStringLiteral("Apply"),QStringLiteral("Применить")},
        {QStringLiteral("Save with a different volume size…"),QStringLiteral("Изменить размер томов в копии…")},
        {QStringLiteral("Open the first volume of a .7z.001 or .zip.001 archive."),QStringLiteral("Откройте первый том архива .7z.001 или .zip.001.")},
        {QStringLiteral("Use F4 to edit a file in a split archive."),QStringLiteral("Для редактирования файла в многотомном архиве используйте F4.")},
        {QStringLiteral("Save as new set…"),QStringLiteral("Сохранить в новые тома…")},
        {QStringLiteral("A new folder will be created beside the original volumes. The original set will not be changed."),QStringLiteral("Рядом с архивом будет создана новая папка со всеми томами. Исходные тома останутся без изменений.")},
        {QStringLiteral("First volume:"),QStringLiteral("Первый том:")},
        {QStringLiteral("Current set:"),QStringLiteral("Исходный архив:")},
        {QStringLiteral("%1 volume(s) · first volume: %2 bytes"),QStringLiteral("Томов: %1 · размер первого: %2 байт")},
        {QStringLiteral("Location:"),QStringLiteral("Расположение:")},
        {QStringLiteral("New folder:"),QStringLiteral("Новая папка:")},
        {QStringLiteral("Keep first volume size"),QStringLiteral("Как первый исходный том")},
        {QStringLiteral("Save copy"),QStringLiteral("Сохранить копию")},
        {QStringLiteral("New volume set: %1"),QStringLiteral("Новый комплект томов: %1")},
        {QStringLiteral("Compare folders by metadata"),QStringLiteral("Сравнить папки по атрибутам")},
        {QStringLiteral("Compare folders by content"),QStringLiteral("Сравнить папки по содержимому")},
        {QStringLiteral("Compare including subfolders"),QStringLiteral("Сравнить с подпапками")},
        {QStringLiteral("Folder differences: %1"),QStringLiteral("Различия в папках: %1")},
        {QStringLiteral("Relative path"),QStringLiteral("Относительный путь")},
        {QStringLiteral("Difference"),QStringLiteral("Различие")},
        {QStringLiteral("Only on the left"),QStringLiteral("Только слева")},
        {QStringLiteral("Only on the right"),QStringLiteral("Только справа")},
        {QStringLiteral("Different type"),QStringLiteral("Разный тип")},
        {QStringLiteral("Different content"),QStringLiteral("Разное содержимое")},
        {QStringLiteral("No differences found, including subfolders."),QStringLiteral("Различий нет, включая подпапки.")},
        {QStringLiteral("Double-click a row to locate the item in the panels."),QStringLiteral("Дважды щёлкните по строке, чтобы выделить объект на панелях.")},
        {QStringLiteral("Comparison limit reached: depth, entry count or path length. No results applied."),QStringLiteral("Достигнут предел глубины, числа объектов или длины путей. Результаты не применены.")},
        {QStringLiteral("Visible items only. Hidden items were excluded."),QStringLiteral("Сравнивались только видимые объекты, без скрытых.")},
        {QStringLiteral("No differences found in visible items, including subfolders."),QStringLiteral("Различий среди видимых объектов нет, включая подпапки.")},
        {QStringLiteral("Comparing files in both panels…"),QStringLiteral("Сравнение файлов на обеих панелях…")},
        {QStringLiteral("Comparison cancelled."),QStringLiteral("Сравнение отменено.")},
        {QStringLiteral("Comparison stopped: changed, unreadable or unsupported entry. Check for links and refresh both panels."),QStringLiteral("Сравнение прервано: объект изменён, недоступен или не поддерживается. Проверьте ссылки и обновите обе панели.")},
        {QStringLiteral("Content differences: left %1, right %2. Subfolders not scanned."),QStringLiteral("Различия по содержимому: слева %1, справа %2. Вложенные папки не проверялись.")},
        {QStringLiteral("Differences: left %1, right %2. File contents were not compared."),QStringLiteral("Различия: слева %1, справа %2. Содержимое файлов не сравнивалось.")},
        {QStringLiteral("Word size (fast bytes):"),QStringLiteral("Размер слова (байт):")},
        {QStringLiteral("Longer matches can improve compression but take more time."),QStringLiteral("Поиск более длинных совпадений может улучшить сжатие, но требует больше времени.")},
        {QStringLiteral("Search cycles (mc):"),QStringLiteral("Циклы поиска (mc):")},
        {QStringLiteral("LZMA/LZMA2 match finder cycles. More cycles can find better matches and take more time."),QStringLiteral("Циклы поиска совпадений LZMA/LZMA2. Большее значение может улучшить сжатие, но требует больше времени.")},
        {QStringLiteral("Match finder (mf):"),QStringLiteral("Поиск совпадений (mf):")},
        {QStringLiteral("LZMA/LZMA2 match finder. Binary trees compress better and are slower; HC4 is faster."),QStringLiteral("Алгоритм поиска совпадений LZMA/LZMA2. Двоичные деревья сжимают лучше, но медленнее; HC4 быстрее.")},
        {QStringLiteral("No split"),QStringLiteral("Не разбивать")},
        {QStringLiteral("Invalid format or options"),QStringLiteral("Неверный формат или параметры")},
        {QStringLiteral("Select one file or use a TAR format."),QStringLiteral("Выберите один файл или формат на основе TAR.")},
        {QStringLiteral("Use Copy for different filesystems."),QStringLiteral("Для разных файловых систем используйте копирование.")},
        // --- toolbar / status ---
        {QStringLiteral("Main"), QStringLiteral("Главная")},
        {QStringLiteral("Add"), QStringLiteral("Добавить")},
        {QStringLiteral("Extract Here"), QStringLiteral("Распаковать здесь")},
        {QStringLiteral("Delete"), QStringLiteral("Удалить")},
        {QStringLiteral("Test"), QStringLiteral("Тест")},
        {QStringLiteral("Ready"), QStringLiteral("Готово")},
        {QStringLiteral("No xdg-open available"), QStringLiteral("xdg-open недоступен")},
        {QStringLiteral("Opening %1"), QStringLiteral("Открытие %1")},
        {QStringLiteral("Refreshed"), QStringLiteral("Обновлено")},
        {QStringLiteral("%1 — not implemented yet"),
         QStringLiteral("%1 — ещё не реализовано")},
        // --- stub menu texts ---
        {QStringLiteral("System menu"), QStringLiteral("Системное меню")},
        {QStringLiteral("Copy To"), QStringLiteral("Копирование в")},
        {QStringLiteral("Move To"), QStringLiteral("Перемещение в")},
        {QStringLiteral("Split file"), QStringLiteral("Разбиение файла")},
        {QStringLiteral("Combine files"), QStringLiteral("Объединение файлов")},
        {QStringLiteral("Comment"), QStringLiteral("Комментарий")},
        {QStringLiteral("Diff"), QStringLiteral("Сравнение")},
        {QStringLiteral("Link"), QStringLiteral("Ссылка")},
        {QStringLiteral("Alternate streams"), QStringLiteral("Альтернативные потоки")},
        // --- file operations ---
        {QStringLiteral("Are you sure you want to delete '%1'?"),
         QStringLiteral("Вы действительно хотите удалить '%1'?")},
        {QStringLiteral("Confirm File Delete"), QStringLiteral("Подтверждение удаления")},
        {QStringLiteral("Deleted %1"), QStringLiteral("Удалено: %1")},
        {QStringLiteral("%1 Properties"), QStringLiteral("Свойства: %1")},
        {QStringLiteral("Name:"), QStringLiteral("Имя:")},
        {QStringLiteral("Full path:"), QStringLiteral("Полный путь:")},
        {QStringLiteral("Size:"), QStringLiteral("Размер:")},
        {QStringLiteral("<directory>"), QStringLiteral("<каталог>")},
        {QStringLiteral("Created:"), QStringLiteral("Создан:")},
        {QStringLiteral("Modified:"), QStringLiteral("Изменён:")},
        {QStringLiteral("Attributes:"), QStringLiteral("Атрибуты:")},
        {QStringLiteral("Directory"), QStringLiteral("Каталог")},
        {QStringLiteral("Folder name:"), QStringLiteral("Имя папки:")},
        {QStringLiteral("New Folder"), QStringLiteral("Новая папка")},
        {QStringLiteral("Folder created"), QStringLiteral("Папка создана")},
        {QStringLiteral("Error Creating Folder"), QStringLiteral("Ошибка создания папки")},
        {QStringLiteral("Cannot create folder '%1'"),
         QStringLiteral("Не удалось создать папку '%1'")},
        {QStringLiteral("File name:"), QStringLiteral("Имя файла:")},
        {QStringLiteral("New File"), QStringLiteral("Новый файл")},
        {QStringLiteral("File created"), QStringLiteral("Файл создан")},
        {QStringLiteral("Error Creating File"), QStringLiteral("Ошибка создания файла")},
        {QStringLiteral("Cannot create file '%1'"),
         QStringLiteral("Не удалось создать файл '%1'")},
        {QStringLiteral("File already exists: %1"),
         QStringLiteral("Файл уже существует: %1")},
        {QStringLiteral("Cannot rename: %1"), QStringLiteral("Не удалось переименовать: %1")},
        // --- options dialog ---
        {QStringLiteral("Options"), QStringLiteral("Настройки")},
        {QStringLiteral("Options saved"), QStringLiteral("Настройки сохранены")},
        {QStringLiteral("General"), QStringLiteral("Общие")},
        {QStringLiteral("Language:"), QStringLiteral("Язык:")},
        {QStringLiteral("Appearance"), QStringLiteral("Внешний вид")},
        {QStringLiteral("Color theme:"), QStringLiteral("Цветовая тема:")},
        {QStringLiteral("Follow system"), QStringLiteral("Как в системе")},
        {QStringLiteral("Light"), QStringLiteral("Светлая")},
        {QStringLiteral("Dark"), QStringLiteral("Тёмная")},
        {QStringLiteral("UI scale:"), QStringLiteral("Масштаб интерфейса:")},
        {QStringLiteral("Font size (pt):"), QStringLiteral("Размер шрифта (пт):")},
        {QStringLiteral("System default"), QStringLiteral("По умолчанию")},
        {QStringLiteral("Show hidden files"), QStringLiteral("Показывать скрытые файлы")},
        {QStringLiteral("UI scale applies after restart."),
         QStringLiteral("Масштаб интерфейса применится после перезапуска.")},
        // --- benchmark ---
        {QStringLiteral("Benchmark"), QStringLiteral("Тест производительности")},
        {QStringLiteral("Running benchmark..."),
         QStringLiteral("Выполняется тест производительности...")},
        {QStringLiteral("Failed"), QStringLiteral("Ошибка")},
        // --- 7zz operations ---
        {QStringLiteral("Select an archive to test"),
         QStringLiteral("Выберите архив для тестирования")},
        {QStringLiteral("Testing archive"), QStringLiteral("Тестирование архива")},
        {QStringLiteral("Testing %1"), QStringLiteral("Тестирование %1")},
        {QStringLiteral("OK: %1"), QStringLiteral("ОК: %1")},
        {QStringLiteral("Test cancelled"), QStringLiteral("Тестирование отменено")},
        {QStringLiteral("Select an archive to extract"),
         QStringLiteral("Выберите архив для распаковки")},
        {QStringLiteral("Extracting"), QStringLiteral("Распаковка")},
        {QStringLiteral("Extracting %1"), QStringLiteral("Распаковка %1")},
        {QStringLiteral("Extracted %1"), QStringLiteral("Распаковано: %1")},
        {QStringLiteral("Extract"), QStringLiteral("Распаковка")},
        {QStringLiteral("Extract cancelled"), QStringLiteral("Распаковка отменена")},
        {QStringLiteral("Select files to add"),
         QStringLiteral("Выберите файлы для добавления")},
        {QStringLiteral("Add to archive"), QStringLiteral("Добавить к архиву")},
        {QStringLiteral("Archive name:"), QStringLiteral("Имя архива:")},
        {QStringLiteral("archive.7z"), QStringLiteral("архив.7z")},
        {QStringLiteral("Creating archive"), QStringLiteral("Создание архива")},
        {QStringLiteral("Adding %1 item(s)"), QStringLiteral("Добавление элементов: %1")},
        {QStringLiteral("Created %1"), QStringLiteral("Создан: %1")},
        {QStringLiteral("Add cancelled"), QStringLiteral("Добавление отменено")},
        {QStringLiteral("Select a file"), QStringLiteral("Выберите файл")},
        {QStringLiteral("Checksum"), QStringLiteral("Контрольная сумма")},
        {QStringLiteral("%1 checksum"), QStringLiteral("Контрольная сумма %1")},
        {QStringLiteral("%1:\n%2"), QStringLiteral("%1:\n%2")},
        {QStringLiteral("%1, %2, %3"), QStringLiteral("%1, %2, %3")},
        {QStringLiteral("Not an archive: %1"), QStringLiteral("Не архив: %1")},
        {QStringLiteral("Extract to"), QStringLiteral("Распаковать в")},
        // --- panel ---
        {QStringLiteral("Up One Level (Backspace)"),
         QStringLiteral("Переход на один уровень вверх (Backspace)")},
        {QStringLiteral("Path not found: %1"), QStringLiteral("Путь не найден: %1")},
        {QStringLiteral("Folders inside archives are not browsable yet"),
         QStringLiteral("Папки внутри архивов пока недоступны для просмотра")},
        {QStringLiteral("Use Extract to get items out of the archive"),
         QStringLiteral("Используйте «Распаковать», чтобы извлечь файлы из архива")},
        {QStringLiteral("folder"), QStringLiteral("папка")},
        // --- model headers ---
        {QStringLiteral("Name"), QStringLiteral("Имя")},
        {QStringLiteral("Extension"), QStringLiteral("Расширение")},
        {QStringLiteral("Size"), QStringLiteral("Размер")},
        {QStringLiteral("Modified"), QStringLiteral("Изменён")},
        {QStringLiteral("Attributes"), QStringLiteral("Атрибуты")},
        // --- progress dialog ---
        {QStringLiteral("Working..."), QStringLiteral("Выполнение...")},
        {QStringLiteral("Cancel"), QStringLiteral("Отмена")},
        {QStringLiteral("Cancelling..."), QStringLiteral("Отмена...")},
        // --- 7zz backend ---
        {QStringLiteral("Cannot start %1"), QStringLiteral("Не удалось запустить %1")},
        {QStringLiteral("7zz exited with code %1"),
         QStringLiteral("7zz завершился с кодом %1")},
        {QStringLiteral("Invalid name"), QStringLiteral("Недопустимое имя")},
        {QStringLiteral("Invalid destination"), QStringLiteral("Недоступная или недопустимая папка назначения")},
        {QStringLiteral("Unsupported archive entry"), QStringLiteral("Архив содержит ссылку или специальный файл. Извлечение отменено.")},
        {QStringLiteral("Cannot list archive"), QStringLiteral("Не удалось прочитать архив")},
        {QStringLiteral("CRC-32 not found in 7zz output"),
         QStringLiteral("CRC-32 не найден в выводе 7zz")},
        {QStringLiteral("Unsupported checksum type: %1"),
         QStringLiteral("Неподдерживаемый тип контрольной суммы: %1")},
        {QStringLiteral("%1 failed (code %2)"), QStringLiteral("%1: сбой (код %2)")},
        {QStringLiteral("Empty %1 output"), QStringLiteral("Пустой вывод %1")},
        {QStringLiteral("Benchmark failed (7zz code %1)"),
         QStringLiteral("Тест производительности не удался (код 7zz %1)")},
    };
    return d;
}

// Russian plurals (CLDR order: one, few, many) for %n messages.
const QHash<QString, QStringList> &ruPlurals() {
    static const QHash<QString, QStringList> d = {
        {QStringLiteral("%n folders"),
         {QStringLiteral("%n папка"), QStringLiteral("%n папки"),
          QStringLiteral("%n папок")}},
        {QStringLiteral("%n files"),
         {QStringLiteral("%n файл"), QStringLiteral("%n файла"),
          QStringLiteral("%n файлов")}},
        {QStringLiteral("%n items (%1)"),
         {QStringLiteral("%n объект (%1)"), QStringLiteral("%n объекта (%1)"),
          QStringLiteral("%n объектов (%1)")}},
        {QStringLiteral("%1\n%n bytes\nModified: %2"),
         {QStringLiteral("%1\n%n байт\nИзменён: %2"),
          QStringLiteral("%1\n%n байта\nИзменён: %2"),
          QStringLiteral("%1\n%n байт\nИзменён: %2")}},
        {QStringLiteral("Are you sure you want to delete %n items?"),
         {QStringLiteral("Вы действительно хотите удалить %n объект?"),
          QStringLiteral("Вы действительно хотите удалить %n объекта?"),
          QStringLiteral("Вы действительно хотите удалить %n объектов?")}},
    };
    return d;
}

// English is the tr() source language; only plural messages need explicit
// forms so that e.g. "1 folder" (not "1 folders") is displayed.
const QHash<QString, QStringList> &enPlurals() {
    static const QHash<QString, QStringList> d = {
        {QStringLiteral("%n folders"),
         {QStringLiteral("%n folder"), QStringLiteral("%n folders")}},
        {QStringLiteral("%n files"),
         {QStringLiteral("%n file"), QStringLiteral("%n files")}},
        {QStringLiteral("%n items (%1)"),
         {QStringLiteral("%n item (%1)"), QStringLiteral("%n items (%1)")}},
        {QStringLiteral("%1\n%n bytes\nModified: %2"),
         {QStringLiteral("%1\n%n byte\nModified: %2"),
          QStringLiteral("%1\n%n bytes\nModified: %2")}},
        {QStringLiteral("Are you sure you want to delete %n items?"),
         {QStringLiteral("Are you sure you want to delete %n item?"),
          QStringLiteral("Are you sure you want to delete %n items?")}},
    };
    return d;
}

// Serves an embedded dictionary instead of a .qm file: simple strings and
// CLDR plural forms, with English falling back to the tr() sources.
class DictTranslator : public QTranslator {
public:
    DictTranslator(const QHash<QString, QString> *simple,
                   const QHash<QString, QStringList> *plurals)
        : m_simple(simple), m_plurals(plurals) {}

    QString translate(const char *context, const char *sourceText,
                      const char *disambiguation, int n) const override
    {
        Q_UNUSED(context);
        const QString k = makeKey(QString::fromUtf8(sourceText), disambiguation);
        if (n >= 0) {
            const QStringList forms = m_plurals->value(k);
            if (forms.isEmpty())
                return QString();
            const int idx = forms.size() >= 3 ? pluralForm(n) : (n == 1 ? 0 : 1);
            QString out = forms.at(qMin(idx, forms.size() - 1));
            out.replace(QStringLiteral("%n"), QString::number(n));
            return out;
        }
        return m_simple->value(k);
    }

private:
    const QHash<QString, QString> *m_simple;
    const QHash<QString, QStringList> *m_plurals;
};

} // namespace

QString language() {
    QString lang = qEnvironmentVariable("SEZ7_LANG");
    if (lang.isEmpty())
        lang = Settings::instance().language();
    return lang == QLatin1String("en") ? QStringLiteral("en") : QStringLiteral("ru");
}

bool isRussian() {
    return language() == QLatin1String("ru");
}

int pluralForm(int n) {
    const int mod10 = n % 10;
    const int mod100 = n % 100;
    if (mod10 == 1 && mod100 != 11)
        return 0; // one: 1, 21, 31, ...
    if (mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14))
        return 1; // few: 2..4, 22..24, ...
    return 2;     // many: 0, 5..9, 11..14, ...
}

void install() {
    static QTranslator *current = nullptr;
    if (current) {
        qApp->removeTranslator(current);
        delete current;
        current = nullptr;
    }
    const QString lang = language();
    QLocale::setDefault(lang == QLatin1String("ru")
                            ? QLocale(QLocale::Russian, QLocale::Russia)
                            : QLocale(QLocale::English, QLocale::UnitedStates));
    if (lang == QLatin1String("ru")) {
        current = new DictTranslator(&ruSimple(), &ruPlurals());
    } else {
        static const QHash<QString, QString> empty;
        current = new DictTranslator(&empty, &enPlurals());
    }
    qApp->installTranslator(current);
}

} // namespace I18n
} // namespace Sez7