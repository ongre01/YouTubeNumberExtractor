#include "MainWindow.h"

#include <QApplication>
#include <QCoreApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("LocalTools");
    QCoreApplication::setApplicationName("YouTubeNumberExtractor");
    QCoreApplication::setApplicationVersion("1.2");

    MainWindow window;
    window.show();
    return app.exec();
}
