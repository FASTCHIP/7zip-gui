#include "mainwindow.h"

#include <QApplication>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("7zip-gui"));
    app.setApplicationDisplayName(QStringLiteral("7-Zip File Manager"));
    app.setOrganizationDomain(QStringLiteral("7zip-gui.local"));

    MainWindow window;
    window.show();
    return app.exec();
}