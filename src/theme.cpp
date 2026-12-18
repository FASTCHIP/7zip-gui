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

namespace {

UiProfile g_activeProfile = UiProfile::Classic;

struct Tokens {
    QString bg;
    QString panel;
    QString surface2;
    QString field;
    QString button;
    QString hover;
    QString accent;
    QString accentText;
    QString border;
    QString text;
    QString muted;
    QString disabled;
    QString selectedBg;
    QString selectedText;
    QString alternate;
    QString header;
    QString toolbar;
    QString toolbarEnd;
    int radius = 3;
    int menuPad = 4;
    int menuItemPadV = 5;
    int menuItemPadH = 24;
    int menuBarPadV = 4;
    int menuBarPadH = 10;
    int toolbarPad = 3;
    int toolbarSpacing = 2;
    int toolButtonPad = 4;
    int headerPadV = 4;
    int headerPadH = 6;
    int inputPadV = 3;
    int inputPadH = 6;
    int buttonPadV = 4;
    int buttonPadH = 12;
    int treeItemPadV = 0;
    int progressPad = 0;
    bool groupBoxes = false;
    bool gradientToolbar = false;
    bool gridLines = false;
};

QString hex(const QColor &c) {
    return c.name(QColor::HexRgb);
}

Tokens classicTokens(bool dark) {
    Tokens t;
    if (dark) {
        t.bg = QStringLiteral("#111820");
        t.panel = QStringLiteral("#18212d");
        t.surface2 = QStringLiteral("#202b39");
        t.field = QStringLiteral("#18212d");
        t.button = QStringLiteral("#293748");
        t.hover = QStringLiteral("#32485c");
        t.accent = QStringLiteral("#2ce4cc");
        t.accentText = QStringLiteral("#111820");
        t.border = QStringLiteral("#35455a");
        t.text = QStringLiteral("#e6edf5");
        t.muted = QStringLiteral("#acbdd2");
        t.disabled = QStringLiteral("#8798ab");
        t.selectedBg = t.accent;
        t.selectedText = QStringLiteral("#111820");
        t.alternate = QStringLiteral("#202b39");
    } else {
        t.bg = QStringLiteral("#f0f0f0");
        t.panel = QStringLiteral("#ffffff");
        t.surface2 = QStringLiteral("#e4e4e4");
        t.field = QStringLiteral("#ffffff");
        t.button = QStringLiteral("#e9edf1");
        t.hover = QStringLiteral("#e8e8e8");
        t.accent = QStringLiteral("#0451a5");
        t.accentText = QStringLiteral("#ffffff");
        t.border = QStringLiteral("#c8c8c8");
        t.text = QStringLiteral("#1e1e1e");
        t.muted = QStringLiteral("#666666");
        t.disabled = QStringLiteral("#666666");
        t.selectedBg = t.accent;
        t.selectedText = QStringLiteral("#ffffff");
        t.alternate = QStringLiteral("#e4e4e4");
    }
    t.header = t.toolbar = dark ? QStringLiteral("#202b39") : QStringLiteral("#fafafa");
    t.toolbarEnd = t.toolbar;
    return t;
}

Tokens modernTokens(bool dark) {
    Tokens t;
    t.radius = 8;
    t.menuPad = 5;
    t.menuItemPadV = 6;
    t.menuItemPadH = 24;
    t.menuBarPadV = 5;
    t.menuBarPadH = 11;
    t.toolbarPad = 5;
    t.toolbarSpacing = 4;
    t.toolButtonPad = 5;
    t.headerPadV = 6;
    t.headerPadH = 8;
    t.inputPadV = 5;
    t.inputPadH = 8;
    t.buttonPadV = 6;
    t.buttonPadH = 14;
    t.treeItemPadV = 2;
    t.groupBoxes = true;
    if (dark) {
        t.bg = QStringLiteral("#131519");
        t.panel = QStringLiteral("#1b1e24");
        t.surface2 = QStringLiteral("#1f232a");
        t.field = QStringLiteral("#23272f");
        t.button = QStringLiteral("#262b34");
        t.hover = QStringLiteral("#262b34");
        t.accent = QStringLiteral("#4c8dff");
        t.accentText = QStringLiteral("#0b1220");
        t.border = QStringLiteral("#2c313a");
        t.text = QStringLiteral("#e9ecf3");
        t.muted = QStringLiteral("#98a1b0");
        t.disabled = QStringLiteral("#98a1b0");
        t.selectedBg = QStringLiteral("#24334f");
        t.selectedText = QStringLiteral("#e9ecf3");
        t.alternate = QStringLiteral("#1f232a");
        t.header = QStringLiteral("#1f232a");
        t.toolbar = QStringLiteral("#1b1e24");
    } else {
        t.bg = QStringLiteral("#f4f6f9");
        t.panel = QStringLiteral("#ffffff");
        t.surface2 = QStringLiteral("#fafbfd");
        t.field = QStringLiteral("#f7f8fb");
        t.button = QStringLiteral("#eef2f7");
        t.hover = QStringLiteral("#f1f4f9");
        t.accent = QStringLiteral("#2563eb");
        t.accentText = QStringLiteral("#ffffff");
        t.border = QStringLiteral("#e4e7ec");
        t.text = QStringLiteral("#151922");
        t.muted = QStringLiteral("#69707d");
        t.disabled = QStringLiteral("#a0a7b4");
        t.selectedBg = QStringLiteral("#e7efff");
        t.selectedText = QStringLiteral("#1d4fd7");
        t.alternate = QStringLiteral("#fafbfd");
        t.header = QStringLiteral("#fafbfd");
        t.toolbar = QStringLiteral("#ffffff");
    }
    t.toolbarEnd = t.toolbar;
    return t;
}

Tokens professionalTokens(bool dark) {
    Tokens t;
    t.radius = 4;
    t.menuPad = 4;
    t.menuItemPadV = 4;
    t.menuItemPadH = 22;
    t.menuBarPadV = 4;
    t.menuBarPadH = 8;
    t.toolbarPad = 4;
    t.toolbarSpacing = 2;
    t.toolButtonPad = 3;
    t.headerPadV = 3;
    t.headerPadH = 6;
    t.inputPadV = 3;
    t.inputPadH = 6;
    t.buttonPadV = 3;
    t.buttonPadH = 10;
    t.treeItemPadV = 0;
    t.groupBoxes = true;
    t.gradientToolbar = true;
    t.gridLines = true;
    if (dark) {
        t.bg = QStringLiteral("#0f1319");
        t.panel = QStringLiteral("#1a2029");
        t.surface2 = QStringLiteral("#1e252f");
        t.field = QStringLiteral("#131920");
        t.button = QStringLiteral("#222b37");
        t.hover = QStringLiteral("#222b37");
        t.accent = QStringLiteral("#5b9bff");
        t.accentText = QStringLiteral("#0b1220");
        t.border = QStringLiteral("#2e3845");
        t.text = QStringLiteral("#e8eef7");
        t.muted = QStringLiteral("#7d8a9e");
        t.disabled = QStringLiteral("#7d8a9e");
        t.selectedBg = QStringLiteral("#1e3c63");
        t.selectedText = QStringLiteral("#eef4ff");
        t.alternate = QStringLiteral("#1b222b");
        t.header = QStringLiteral("#1c232d");
        t.toolbar = QStringLiteral("#171c24");
        t.toolbarEnd = QStringLiteral("#1b212a");
    } else {
        t.bg = QStringLiteral("#e9edf3");
        t.panel = QStringLiteral("#ffffff");
        t.surface2 = QStringLiteral("#f6f8fb");
        t.field = QStringLiteral("#ffffff");
        t.button = QStringLiteral("#eff2f7");
        t.hover = QStringLiteral("#f1f5fb");
        t.accent = QStringLiteral("#2563eb");
        t.accentText = QStringLiteral("#ffffff");
        t.border = QStringLiteral("#ccd5e1");
        t.text = QStringLiteral("#1a2331");
        t.muted = QStringLiteral("#8493a8");
        t.disabled = QStringLiteral("#8493a8");
        t.selectedBg = QStringLiteral("#d9e7ff");
        t.selectedText = QStringLiteral("#0f2f61");
        t.alternate = QStringLiteral("#fbfcfe");
        t.header = QStringLiteral("#f1f4f9");
        t.toolbar = QStringLiteral("#f7f9fc");
        t.toolbarEnd = QStringLiteral("#eff2f7");
    }
    return t;
}

Tokens tokensFor(UiProfile profile, bool dark) {
    switch (profile) {
    case UiProfile::Modern:
        return modernTokens(dark);
    case UiProfile::Professional:
        return professionalTokens(dark);
    case UiProfile::Classic:
    default:
        return classicTokens(dark);
    }
}

QPalette paletteFor(const Tokens &t) {
    QPalette p;
    p.setColor(QPalette::Window, QColor(t.bg));
    p.setColor(QPalette::WindowText, QColor(t.text));
    p.setColor(QPalette::Base, QColor(t.field));
    p.setColor(QPalette::AlternateBase, QColor(t.alternate));
    p.setColor(QPalette::Text, QColor(t.text));
    p.setColor(QPalette::Button, QColor(t.button));
    p.setColor(QPalette::ButtonText, QColor(t.text));
    p.setColor(QPalette::Highlight, QColor(t.selectedBg));
    p.setColor(QPalette::HighlightedText, QColor(t.selectedText));
    p.setColor(QPalette::Link, QColor(t.accent));
    p.setColor(QPalette::LinkVisited, QColor(t.accent).darker(115));
    p.setColor(QPalette::ToolTipBase, QColor(t.panel));
    p.setColor(QPalette::ToolTipText, QColor(t.text));
    p.setColor(QPalette::PlaceholderText, QColor(t.muted));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(t.disabled));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(t.disabled));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(t.disabled));
    p.setColor(QPalette::Mid, QColor(t.border));
    return p;
}

// Classic keeps the original PTSR stylesheet byte-for-byte.
QString classicStyleSheet(bool dark) {
    const QString bg = dark ? QStringLiteral("#111820") : QStringLiteral("#f0f0f0");
    const QString panel = dark ? QStringLiteral("#18212d") : QStringLiteral("#ffffff");
    const QString toolbar = dark ? QStringLiteral("#202b39") : QStringLiteral("#fafafa");
    const QString border = dark ? QStringLiteral("#35455a") : QStringLiteral("#c8c8c8");
    const QString hover = dark ? QStringLiteral("#32485c") : QStringLiteral("#e8e8e8");
    const QString accent = dark ? QStringLiteral("#2ce4cc") : QStringLiteral("#0451a5");
    const QString text = dark ? QStringLiteral("#e6edf5") : QStringLiteral("#1e1e1e");
    const QString selectedText = dark ? QStringLiteral("#111820") : QStringLiteral("#ffffff");
    const QString fieldBg = dark ? QStringLiteral("#18212d") : QStringLiteral("#ffffff");

    return QStringLiteral(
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
        .arg(bg, panel, toolbar, border, hover, text, accent, selectedText, fieldBg);
}

QString styledSheet(const Tokens &t, bool gridLines) {
    const QString toolbarBg = t.gradientToolbar
        ? QStringLiteral("qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:1 %2)")
              .arg(t.toolbar, t.toolbarEnd)
        : t.toolbar;
    QString qss = QStringLiteral(
        "QMainWindow, QDialog { background: $bg$; }"
        "QMenuBar { background: $toolbar$; color: $text$; padding: 1px 4px; "
        "border-bottom: 1px solid $border$; }"
        "QMenuBar::item { padding: $mv$px $mh$px; background: transparent; "
        "border-radius: $r$px; }"
        "QMenuBar::item:selected { background: $hover$; }"
        "QMenu { background: $panel$; color: $text$; border: 1px solid $border$; "
        "border-radius: $r2$px; padding: $mp$px; }"
        "QMenu::item { padding: $miv$px 28px $miv$px $miL$px; border-radius: $r$px; }"
        "QMenu::item:selected { background: $selBg$; color: $selText$; }"
        "QMenu::item:disabled { color: $muted$; }"
        "QMenu::separator { height: 1px; background: $border$; margin: 5px 8px; }"
        "QToolBar { background: $toolbarBg$; border: 0; "
        "border-bottom: 1px solid $border$; padding: $tbPad$px 6px; "
        "spacing: $tbSpace$px; }"
        "QToolBar::separator { background: $border$; width: 1px; margin: 5px 4px; }"
        "QToolButton { color: $text$; padding: $tbBtn$px 5px; "
        "border: 1px solid transparent; border-radius: $r$px; }"
        "QToolButton:hover { background: $hover$; border-color: $border$; }"
        "QToolButton:pressed { background: $panel$; }"
        "QToolButton:checked { background: $selBg$; border-color: $accent$; }"
        "QHeaderView::section { background: $header$; color: $text$; border: 0; "
        "border-bottom: 1px solid $border$; padding: $hpV$px $hpH$px; "
        "font-weight: 600; }"
        "QLineEdit, QComboBox { border: 1px solid $border$; border-radius: $r$px; "
        "padding: $ipV$px $ipH$px; background: $field$; color: $text$; "
        "selection-background-color: $accent$; selection-color: $accentText$; }"
        "QLineEdit:focus, QComboBox:focus { border-color: $accent$; }"
        "QStatusBar { background: $surface2$; color: $muted$; "
        "border-top: 1px solid $border$; }"
        "QTreeView, QListView, QTableView { border: 1px solid $border$; "
        "border-radius: $r$px; background: $panel$; color: $text$; "
        "alternate-background-color: $alternate$; }"
        "QTreeView::item, QListView::item, QTableView::item { padding: $tiv$px 0; }"
        "QTreeView::item:selected, QListView::item:selected, "
        "QTableView::item:selected { background: $selBg$; color: $selText$; }"
        "QProgressBar { border: 1px solid $border$; border-radius: $r$px; "
        "background: $field$; color: $text$; text-align: center; }"
        "QProgressBar::chunk { background: $accent$; border-radius: $r$px; }"
        "QPushButton { background: $button$; color: $text$; "
        "border: 1px solid $border$; border-radius: $r$px; "
        "padding: $bpV$px $bpH$px; }"
        "QPushButton:hover { background: $hover$; border-color: $accent$; }"
        "QPushButton:default { background: $accent$; color: $accentText$; "
        "border-color: $accent$; }"
        "QGroupBox { border: 1px solid $border$; border-radius: $r$px; "
        "margin-top: 10px; padding-top: 8px; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }"
        "QToolTip { background: $panel$; color: $text$; border: 1px solid $border$; "
        "padding: 4px; }");

    const QList<QPair<QString, QString>> vars = {
        {QStringLiteral("$bg$"), t.bg},
        {QStringLiteral("$panel$"), t.panel},
        {QStringLiteral("$surface2$"), t.surface2},
        {QStringLiteral("$field$"), t.field},
        {QStringLiteral("$button$"), t.button},
        {QStringLiteral("$hover$"), t.hover},
        {QStringLiteral("$accent$"), t.accent},
        {QStringLiteral("$accentText$"), t.accentText},
        {QStringLiteral("$border$"), t.border},
        {QStringLiteral("$text$"), t.text},
        {QStringLiteral("$muted$"), t.muted},
        {QStringLiteral("$selBg$"), t.selectedBg},
        {QStringLiteral("$selText$"), t.selectedText},
        {QStringLiteral("$alternate$"), t.alternate},
        {QStringLiteral("$header$"), t.header},
        {QStringLiteral("$toolbar$"), t.toolbar},
        {QStringLiteral("$toolbarBg$"), toolbarBg},
        {QStringLiteral("$r$"), QString::number(t.radius)},
        {QStringLiteral("$r2$"), QString::number(t.radius)},
        {QStringLiteral("$mp$"), QString::number(t.menuPad)},
        {QStringLiteral("$miv$"), QString::number(t.menuItemPadV)},
        {QStringLiteral("$miL$"), QString::number(t.menuItemPadH)},
        {QStringLiteral("$mv$"), QString::number(t.menuBarPadV)},
        {QStringLiteral("$mh$"), QString::number(t.menuBarPadH)},
        {QStringLiteral("$tbPad$"), QString::number(t.toolbarPad)},
        {QStringLiteral("$tbSpace$"), QString::number(t.toolbarSpacing)},
        {QStringLiteral("$tbBtn$"), QString::number(t.toolButtonPad)},
        {QStringLiteral("$hpV$"), QString::number(t.headerPadV)},
        {QStringLiteral("$hpH$"), QString::number(t.headerPadH)},
        {QStringLiteral("$ipV$"), QString::number(t.inputPadV)},
        {QStringLiteral("$ipH$"), QString::number(t.inputPadH)},
        {QStringLiteral("$bpV$"), QString::number(t.buttonPadV)},
        {QStringLiteral("$bpH$"), QString::number(t.buttonPadH)},
        {QStringLiteral("$tiv$"), QString::number(t.treeItemPadV)},
    };
    for (const auto &kv : vars)
        qss.replace(kv.first, kv.second);
    if (gridLines)
        qss += QStringLiteral("QTreeView, QTableView { gridline-color: %1; }").arg(t.border);
    return qss;
}

#ifndef _WIN32
QString gsettingsGet(const QString &schema, const QString &key) {
    QProcess proc;
    proc.start(QStringLiteral("/usr/bin/gsettings"),
               QStringList() << QStringLiteral("get") << schema << key);
    if (!proc.waitForFinished(1500))
        return QString();
    return QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed();
}
#endif

} // namespace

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

void Theme::apply(bool dark) {
    apply(dark, Settings::instance().uiProfile());
}

void Theme::apply(bool dark, UiProfile profile) {
    g_activeProfile = profile;
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;
    const Tokens tokens = tokensFor(profile, dark);
    app->setPalette(paletteFor(tokens));
    if (profile == UiProfile::Classic)
        app->setStyleSheet(classicStyleSheet(dark));
    else
        app->setStyleSheet(styledSheet(tokens, tokens.gridLines));
}

UiProfile Theme::activeProfile() {
    return g_activeProfile;
}

int Theme::toolbarIconSize(UiProfile profile) {
    switch (profile) {
    case UiProfile::Modern:
        return 24;
    case UiProfile::Professional:
        return 18;
    case UiProfile::Classic:
    default:
        return 20;
    }
}

} // namespace Sez7
