#pragma once

#include <QString>

namespace Sez7 {
namespace WinIntegration {

// Adds or removes the classic Explorer context-menu cascade for the current
// user (HKCU\Software\Classes\*\shell\Z-ZIP and the Directory/Drive variants).
// The commands call the executable at exePath with the same verbs as the
// Linux Caja extension: add, add-7z, add-zip, add-volume, split, combine,
// extract-here, extract-folder, extract-to, test, open.
bool setExplorerContextMenu(bool enable, const QString &exePath, bool russian);

// True when the file-type cascade key exists in HKCU.
bool explorerContextMenuEnabled();

} // namespace WinIntegration
} // namespace Sez7
