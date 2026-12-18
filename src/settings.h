#pragma once

#include <QString>
#include <QJsonObject>
#include <QStringList>

namespace Sez7 {

enum class ThemeMode { FollowSystem = 0, Light = 1, Dark = 2 };
enum class UiProfile { Classic = 0, Modern = 1, Professional = 2 };

// Persistent application settings (INI, ~/.config/z-zip/z-zip.conf).
// Replaces the original's registry key Software\7-Zip\FM.
class Settings {
public:
    static Settings &instance();

    ThemeMode themeMode() const;
    void setThemeMode(ThemeMode mode);

    UiProfile uiProfile() const; // "ui/profile": classic (default), modern, professional
    void setUiProfile(UiProfile profile);
    static QString uiProfileKey(UiProfile profile);
    static UiProfile uiProfileFromKey(const QString &key);

    int uiScalePercent() const; // 80..200; 100 = system default
    void setUiScalePercent(int percent);

    int fontSizePt() const; // 0 = system default font
    void setFontSizePt(int points);

    QString bookmark(int slot) const; // slot 0..9
    void setBookmark(int slot, const QString &path);

    bool showHiddenFiles() const;
    void setShowHiddenFiles(bool on);

    QJsonObject profiles() const;
    void setProfiles(const QJsonObject &profiles);
    QJsonObject compression(bool multi) const;
    void setCompression(bool multi,const QJsonObject &options);
    QJsonObject limits() const;
    void setLimits(int gib,int entries,int reserveMiB);
    int splitSize() const;
    void setSplitSize(int mib);
    bool toolbar(const QString &key,bool fallback=true) const;
    void setToolbar(const QString &key,bool value);
    QStringList recentArchives() const;
    bool rememberArchives() const;
    void setRememberArchives(bool on);
    void trackArchive(const QString &path);
    void clearArchives();
    QString language() const; // "ru" (default) or "en"
    void setLanguage(const QString &lang);

private:
    QStringList m_recent;
    Settings();
};

} // namespace Sez7
