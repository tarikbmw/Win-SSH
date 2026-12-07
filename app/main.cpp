#include "AppSettings.h"
#include "Language.h"
#include "MainWindow.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("WinSSH");
    QApplication::setOrganizationName("Bitstore");
    QApplication::setApplicationVersion(WINSSH_VERSION);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/winssh.png")));

    // The language is a setting; English is written as the default the first time.
    Language::load(AppSettings::language());

    MainWindow window;
    window.show();
    return app.exec();
}
