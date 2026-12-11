#include "mainwindow.h"

#include "settings.h"
#include "theme.h"

#include <QApplication>
#include <QFont>
#include <QTimer>

int main(int argc, char *argv[]) {
    // Apply UI scale before QApplication creation (QT_SCALE_FACTOR).
    Sez7::Settings &settings = Sez7::Settings::instance();
    const int scale = settings.uiScalePercent();
    if (scale > 0 && scale != 100)
        qputenv("QT_SCALE_FACTOR", QByteArray::number(double(scale) / 100.0, 'f', 2));
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "1");

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("7zip-gui"));
    app.setApplicationDisplayName(QStringLiteral("7-Zip File Manager"));
    app.setOrganizationDomain(QStringLiteral("7zip-gui.local"));

    // Font size (applied live).
    if (settings.fontSizePt() > 0) {
        QFont font(app.font());
        font.setPointSizeF(double(settings.fontSizePt()));
        app.setFont(font);
    }

    // Theme (applied live); SEZ7_THEME=dark|light overrides for testing.
    bool dark = Sez7::Theme::resolveDark(settings.themeMode());
    const QByteArray themeOverride = qgetenv("SEZ7_THEME");
    if (themeOverride == "dark")
        dark = true;
    else if (themeOverride == "light")
        dark = false;
    Sez7::Theme::apply(dark);

    MainWindow window;
    window.show();

    // CI/test hooks: SEZ7_SHOT=<path.png> grabs the window; SEZ7_DUMP=1 prints UI state.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    const bool autoTest = !shotPath.isEmpty() || qEnvironmentVariableIsSet("SEZ7_DUMP");
    if (autoTest) {
        QTimer::singleShot(600, [&window, &app, shotPath]() {
            if (qEnvironmentVariableIsSet("SEZ7_DUMP"))
                fputs(qPrintable(window.debugState()), stdout);
            if (!shotPath.isEmpty())
                window.grab().save(shotPath);
            app.quit();
        });
    }
    return app.exec();
}
