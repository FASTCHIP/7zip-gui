#pragma once

#include "settings.h"

#include <QString>

namespace Sez7 {

// Applies light/dark palettes plus QSS polish.
class Theme {
public:
    static bool resolveDark(ThemeMode mode);
    static void apply(bool dark);
    static bool systemPrefersDark();
};

} // namespace Sez7
