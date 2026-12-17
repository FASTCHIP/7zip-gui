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

// Palette tokens follow the PTSR visual language: light is neutral white/grey
// with a blue accent, dark is graphite #111820/#18212D with a teal accent.
static QPalette buildLight() {
    QPalette p;
    const QColor bg(0xf0, 0xf0, 0xf0), panel(0xff, 0xff, 0xff), border(0xc8, 0xc8, 0xc8);
    const QColor text(0x1e, 0x1e, 0x1e), muted(0x66, 0x66, 0x66), accent(0x04, 0x51, 0xa5);
    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, panel);
    p.setColor(QPalette::AlternateBase, QColor(0xe4, 0xe4, 0xe4));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(0xe9, 0xed, 0xf1));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::LinkVisited, accent.darker(115));
    p.setColor(QPalette::ToolTipBase, panel);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Disabled, QPalette::Text, muted);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, muted);
    p.setColor(QPalette::Disabled, QPalette::WindowText, muted);
    p.setColor(QPalette::Mid, border);
    return p;
}

static QPalette buildDark() {
    QPalette p;
    const QColor bg(0x11, 0x18, 0x20), panel(0x18, 0x21, 0x2d), border(0x35, 0x45, 0x5a);
    const QColor text(0xe6, 0xed, 0xf5), muted(0xac, 0xbd, 0xd2), accent(0x2c, 0xe4, 0xcc);
    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, panel);
    p.setColor(QPalette::AlternateBase, QColor(0x20, 0x2b, 0x39));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(0x29, 0x37, 0x48));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, QColor(0x11, 0x18, 0x20));
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::LinkVisited, accent.darker(115));
    p.setColor(QPalette::ToolTipBase, QColor(0x20, 0x2b, 0x39));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x87, 0x98, 0xab));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x87, 0x98, 0xab));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x87, 0x98, 0xab));
    p.setColor(QPalette::Mid, border);
    return p;
}

void Theme::apply(bool dark) {
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;
    app->setPalette(dark ? buildDark() : buildLight());

    const QString bg = dark ? QStringLiteral("#111820") : QStringLiteral("#f0f0f0");
    const QString panel = dark ? QStringLiteral("#18212d") : QStringLiteral("#ffffff");
    const QString toolbar = dark ? QStringLiteral("#202b39") : QStringLiteral("#fafafa");
    const QString border = dark ? QStringLiteral("#35455a") : QStringLiteral("#c8c8c8");
    const QString hover = dark ? QStringLiteral("#32485c") : QStringLiteral("#e8e8e8");
    const QString accent = dark ? QStringLiteral("#2ce4cc") : QStringLiteral("#0451a5");
    const QString text = dark ? QStringLiteral("#e6edf5") : QStringLiteral("#1e1e1e");
    const QString selectedText = dark ? QStringLiteral("#111820") : QStringLiteral("#ffffff");
    const QString fieldBg = dark ? QStringLiteral("#18212d") : QStringLiteral("#ffffff");

    app->setStyleSheet(QStringLiteral(
        "QMainWindow, QDialog { background: %1; }"
        "QMenuBar { background: %1; color: %6; }"
        "QMenuBar::item { padding: 4px 10px; background: transparent; border-radius: 3px; }"
        "QMenuBar::item:selected { background: %5; }"
        "QMenu { background: %2; color: %6; border: 1px solid %4; padding: 4px; }"
        "QMenu::item { padding: 5px 28px 5px 24px; border-radius: 3px; }"
        "QMenu::item:selected { background: %7; color: %8; }"
        "QMenu::separator { height: 1px; background: %4; margin: 4px 8px; }"
        "QToolBar { background: %3; border: 0; padding: 3px; spacing: 2px; }"
        "QToolBar::separator { background: %4; width: 1px; margin: 4px 3px; }"
        "QToolButton { color: %6; padding: 4px; border-radius: 3px; }"
        "QToolButton:hover { background: %5; }"
        "QToolButton:pressed { background: %2; }"
        "QHeaderView::section { background: %3; color: %6; border: 0; border-bottom: 1px solid %4; padding: 4px 6px; }"
        "QLineEdit, QComboBox { border: 1px solid %4; border-radius: 3px; padding: 3px 6px; background: %9; color: %6; }"
        "QLineEdit:focus, QComboBox:focus { border-color: %7; }"
        "QStatusBar { background: %1; color: %6; border-top: 1px solid %4; }"
        "QTreeView, QListView, QTableView { border: 1px solid %4; border-radius: 3px; background: %9; color: %6; alternate-background-color: %3; }"
        "QTreeView::item:selected, QListView::item:selected, QTableView::item:selected { background: %7; color: %8; }"
        "QProgressBar { border: 1px solid %4; border-radius: 3px; background: %9; color: %6; text-align: center; }"
        "QProgressBar::chunk { background: %7; }"
        "QPushButton { background: %5; color: %6; border: 1px solid %4; border-radius: 3px; padding: 4px 12px; }"
        "QPushButton:hover { border-color: %7; }"
        "QPushButton:default { border-color: %7; }")
        .arg(bg, panel, toolbar, border, hover, text, accent, selectedText, fieldBg));
}

} // namespace Sez7
