#pragma once

#include <QColor>
#include <QString>

// The application's settings, all kept in one configuration file
// (settings.ini in the application data folder). The settings form and the
// rest of the program read and write them through these functions.
namespace AppSettings {

// Folder that holds profiles.json. Default: the application data folder.
QString profilesFolder();
void setProfilesFolder(const QString& folder);

// Folder offered first when choosing a private key file. Default: ~/.ssh.
QString keysFolder();
void setKeysFolder(const QString& folder);

// Code of the interface language, e.g. "en". Written as English on first use.
QString language();
void setLanguage(const QString& code);

// How many files a copy works on at a time (1 to kMaxCopyThreads). Each
// thread past the first opens its own connection to a server. Default: 2.
constexpr int kMaxCopyThreads = 8;
int copyThreads();
void setCopyThreads(int threads);

// Command line of the program that Edit opens files with; the file is added
// as its last argument. Empty (the default): the system's text editor.
QString editor();
void setEditor(const QString& command);

// Font size (in points) and colours of the file panels and of the terminal.
struct Appearance {
    int panelFontSize = 10;
    QColor panelText;
    QColor panelBackground;
    int terminalFontSize = 10;
    QColor terminalText;
    QColor terminalBackground;

    bool operator==(const Appearance&) const = default;
};
Appearance defaultAppearance(); // follows the system's fonts and colours
Appearance appearance();
void setAppearance(const Appearance& appearance);

}
