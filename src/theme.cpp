#include "theme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QProcess>
#ifdef _WIN32
#include <QSettings>
#include <QVariant>
#endif

namespace Sez7 {

#ifndef _WIN32
static QString gsettingsGet(const QString &schema, const QString &key) {
    QProcess proc;
    proc.start(QStringLiteral("/usr/bin/gsettings"),
               QStringList() << QStringLiteral("get") << schema << key);
    if (!proc.waitForFinished(1500))
        return QString();
    return QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed();
}
#endif

bool Theme::systemPrefersDark() {
#ifdef _WIN32
    // Windows has neither GTK nor gsettings: the per-user personalization flag
    // in HKCU decides. AppsUseLightTheme is a DWORD, 0 means the dark theme.
    QSettings personalize(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows"
                       "\\CurrentVersion\\Themes\\Personalize"),
        QSettings::NativeFormat);
    const QVariant value = personalize.value(QStringLiteral("AppsUseLightTheme"));
    if (!value.isValid())
        return false;
    bool ok = false;
    const int light = value.toInt(&ok);
    return ok && light == 0;
#else
    const QByteArray gtkTheme = qgetenv("GTK_THEME");
    if (!gtkTheme.isEmpty())
        return QString::fromLocal8Bit(gtkTheme).contains(QStringLiteral("dark"),
                                                         Qt::CaseInsensitive);

    const QString colorScheme =
        gsettingsGet(QStringLiteral("org.gnome.desktop.interface"),
                     QStringLiteral("color-scheme"));
    if (colorScheme.contains(QStringLiteral("prefer-dark")))
        return true;
    if (colorScheme.contains(QStringLiteral("prefer-light")))
        return false;

    const char *const schemas[] = {"org.gnome.desktop.interface", "org.mate.interface"};
    for (const char *schema : schemas) {
        const QString theme =
            gsettingsGet(QString::fromLatin1(schema), QStringLiteral("gtk-theme"));
        if (theme.contains(QStringLiteral("dark"), Qt::CaseInsensitive))
            return true;
    }
    return false;
#endif
}

bool Theme::resolveDark(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Dark:
        return true;
    case ThemeMode::Light:
        return false;
    case ThemeMode::FollowSystem:
        break;
    }
    return systemPrefersDark();
}

static QPalette buildLight() {
    QPalette p;
    const QColor window(0xf6, 0xf7, 0xf9);
    const QColor base(0xff, 0xff, 0xff);
    const QColor text(0x20, 0x21, 0x24);
    const QColor highlight(0x2f, 0x6f, 0xeb);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0xef, 0xf1, 0xf4));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, window);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::Link, highlight);
    p.setColor(QPalette::ToolTipBase, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, QColor(0x8a, 0x8d, 0x93));
    return p;
}

static QPalette buildDark() {
    QPalette p;
    const QColor window(0x23, 0x26, 0x2b);
    const QColor base(0x1b, 0x1e, 0x23);
    const QColor text(0xe6, 0xe8, 0xeb);
    const QColor highlight(0x2f, 0x6f, 0xeb);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x2a, 0x2e, 0x34));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, window);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::Link, QColor(0x6c, 0xa4, 0xff));
    p.setColor(QPalette::ToolTipBase, QColor(0x3a, 0x3e, 0x44));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, QColor(0x9a, 0x9d, 0xa3));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x8a, 0x8d, 0x93));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x8a, 0x8d, 0x93));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x8a, 0x8d, 0x93));
    return p;
}

void Theme::apply(bool dark) {
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;
    app->setPalette(dark ? buildDark() : buildLight());

    const QString border = dark ? QStringLiteral("rgba(255,255,255,0.14)")
                                : QStringLiteral("rgba(0,0,0,0.18)");
    const QString hover = dark ? QStringLiteral("rgba(255,255,255,0.10)")
                               : QStringLiteral("rgba(0,0,0,0.08)");
    const QString selection = QStringLiteral("#2f6feb");
    const QString fieldBg = dark ? QStringLiteral("#1b1e23") : QStringLiteral("#ffffff");

    app->setStyleSheet(QStringLiteral(
        "QMenuBar::item { padding: 4px 10px; background: transparent; border-radius: 4px; }"
        "QMenuBar::item:selected { background: %1; }"
        "QMenu { border: 1px solid %2; border-radius: 8px; padding: 4px; }"
        "QMenu::item { padding: 5px 28px 5px 24px; border-radius: 4px; }"
        "QMenu::item:selected { background: %3; color: white; }"
        "QMenu::separator { height: 1px; background: %2; margin: 4px 8px; }"
        "QToolBar { border: 0; padding: 3px; spacing: 2px; }"
        "QToolButton { padding: 4px; border-radius: 6px; }"
        "QToolButton:hover { background: %1; }"
        "QHeaderView::section { background: transparent; border: 0; border-bottom: 1px solid %2; padding: 4px 6px; }"
        "QLineEdit, QComboBox { border: 1px solid %2; border-radius: 6px; padding: 3px 6px; background: %4; }"
        "QLineEdit:focus, QComboBox:focus { border-color: %3; }"
        "QStatusBar { border-top: 1px solid %2; }"
        "QTreeView, QListView { border: 1px solid %2; border-radius: 6px; background: %4; }")
        .arg(hover, border, selection, fieldBg));
}

} // namespace Sez7
