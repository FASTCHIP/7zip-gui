#pragma once

#include "settings.h"

#include <QString>

namespace Sez7 {

// Applies light/dark palettes plus QSS polish. Profiles select palette,
// density and control geometry while keeping the PTSR light/dark language.
class Theme {
public:
    static bool resolveDark(ThemeMode mode);
    static void apply(bool dark);
    static void apply(bool dark, UiProfile profile);
    static UiProfile activeProfile();
    static int toolbarIconSize(UiProfile profile);
    static bool systemPrefersDark();
};

} // namespace Sez7
