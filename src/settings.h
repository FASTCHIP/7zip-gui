#pragma once

#include <QString>

namespace Sez7 {

enum class ThemeMode { FollowSystem = 0, Light = 1, Dark = 2 };

// Persistent application settings (INI, ~/.config/7zip-gui/7zip-gui.conf).
// Replaces the original's registry key Software\7-Zip\FM.
class Settings {
public:
    static Settings &instance();

    ThemeMode themeMode() const;
    void setThemeMode(ThemeMode mode);

    int uiScalePercent() const; // 80..200; 100 = system default
    void setUiScalePercent(int percent);

    int fontSizePt() const; // 0 = system default font
    void setFontSizePt(int points);

    QString bookmark(int slot) const; // slot 0..9
    void setBookmark(int slot, const QString &path);

    bool showHiddenFiles() const;
    void setShowHiddenFiles(bool on);

    QString language() const; // "ru" (default) or "en"
    void setLanguage(const QString &lang);

private:
    Settings();
};

} // namespace Sez7
