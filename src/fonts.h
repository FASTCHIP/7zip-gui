#pragma once

#include <QString>
#include <QStringList>

namespace Sez7 {
namespace Fonts {

// Loads all bundled font files (*.ttf/*.otf/*.ttc/*.otc) from a directory
// into the Qt font database, so the app does not depend on the system font
// set. Returns the number of successfully loaded files.
int loadFromDirectory(const QString &dir);

// Preferred UI family among the loaded bundled fonts (broad coverage first).
QString uiFamily();

// All family names registered from the bundled fonts.
QStringList loadedFamilies();

} // namespace Fonts
} // namespace Sez7
