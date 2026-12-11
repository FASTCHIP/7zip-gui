#include "mainwindow.h"

#include <QApplication>
#include <QTimer>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("7zip-gui"));
    app.setApplicationDisplayName(QStringLiteral("7-Zip File Manager"));
    app.setOrganizationDomain(QStringLiteral("7zip-gui.local"));

    MainWindow window;
    window.show();

    // CI/test hook: SEZ7_SHOT=<path.png> — grab the window and quit.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    if (!shotPath.isEmpty()) {
        QTimer::singleShot(400, [&window, &app, shotPath]() {
            window.grab().save(shotPath);
            app.quit();
        });
    }
    return app.exec();
}