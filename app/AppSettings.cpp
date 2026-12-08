#include "AppSettings.h"

#include "Language.h"
#include "ProfileStore.h"

#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QPalette>
#include <QSettings>

#include <algorithm>

namespace {

QSettings openSettings()
{
    return QSettings(ProfileStore::settingsPath(), QSettings::IniFormat);
}

// A value equal to its default is not stored, so that the default keeps
// following the system (for example after a theme change).
template <typename T>
void store(QSettings& settings, const char* key, const T& value, const T& defaultValue)
{
    if (value == defaultValue)
        settings.remove(key);
    else
        settings.setValue(key, value);
}

QString colorName(const QColor& color)
{
    return color.name(QColor::HexRgb);
}

QColor readColor(const QSettings& settings, const char* key, const QColor& fallback)
{
    const QColor color(settings.value(key).toString());
    return color.isValid() ? color : fallback;
}

int pointSize(const QFont& font)
{
    return font.pointSize() > 0 ? font.pointSize() : 10;
}

} // namespace

QString AppSettings::profilesFolder()
{
    const QString folder = openSettings().value("folders/profiles").toString();
    return folder.isEmpty() ? ProfileStore::dataFolder() : folder;
}

void AppSettings::setProfilesFolder(const QString& folder)
{
    QSettings settings = openSettings();
    store(settings, "folders/profiles", QDir::cleanPath(folder), QDir::cleanPath(ProfileStore::dataFolder()));
}

QString AppSettings::keysFolder()
{
    const QString folder = openSettings().value("folders/sshKeys").toString();
    return folder.isEmpty() ? QDir::homePath() + QStringLiteral("/.ssh") : folder;
}

void AppSettings::setKeysFolder(const QString& folder)
{
    QSettings settings = openSettings();
    store(settings, "folders/sshKeys", QDir::cleanPath(folder), QDir::cleanPath(QDir::homePath() + "/.ssh"));
}

QString AppSettings::language()
{
    QSettings settings = openSettings();
    if (!settings.contains("language"))
        settings.setValue("language", Language::kDefaultCode);
    return settings.value("language").toString();
}

void AppSettings::setLanguage(const QString& code)
{
    openSettings().setValue("language", code);
}

int AppSettings::copyThreads()
{
    return std::clamp(openSettings().value("transfers/threads", 2).toInt(), 1, kMaxCopyThreads);
}

void AppSettings::setCopyThreads(int threads)
{
    QSettings settings = openSettings();
    store(settings, "transfers/threads", std::clamp(threads, 1, kMaxCopyThreads), 2);
}

QString AppSettings::editor()
{
    return openSettings().value("edit/editor").toString().trimmed();
}

void AppSettings::setEditor(const QString& command)
{
    QSettings settings = openSettings();
    store(settings, "edit/editor", command.trimmed(), QString());
}

AppSettings::Appearance AppSettings::defaultAppearance()
{
    const QPalette palette = QApplication::palette();
    Appearance a;
    a.panelFontSize = pointSize(QApplication::font());
    a.panelText = palette.color(QPalette::Active, QPalette::Text);
    a.panelBackground = palette.color(QPalette::Active, QPalette::Base);
    a.terminalFontSize = pointSize(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    a.terminalText = QColor(0xd0, 0xd0, 0xd0);
    a.terminalBackground = QColor(0, 0, 0);
    return a;
}

AppSettings::Appearance AppSettings::appearance()
{
    const QSettings settings = openSettings();
    const Appearance d = defaultAppearance();
    Appearance a;
    a.panelFontSize = settings.value("appearance/panelFontSize", d.panelFontSize).toInt();
    a.panelText = readColor(settings, "appearance/panelTextColor", d.panelText);
    a.panelBackground = readColor(settings, "appearance/panelBackgroundColor", d.panelBackground);
    a.terminalFontSize = settings.value("appearance/terminalFontSize", d.terminalFontSize).toInt();
    a.terminalText = readColor(settings, "appearance/terminalTextColor", d.terminalText);
    a.terminalBackground = readColor(settings, "appearance/terminalBackgroundColor", d.terminalBackground);
    return a;
}

void AppSettings::setAppearance(const Appearance& a)
{
    QSettings settings = openSettings();
    const Appearance d = defaultAppearance();
    store(settings, "appearance/panelFontSize", a.panelFontSize, d.panelFontSize);
    store(settings, "appearance/panelTextColor", colorName(a.panelText), colorName(d.panelText));
    store(settings, "appearance/panelBackgroundColor", colorName(a.panelBackground), colorName(d.panelBackground));
    store(settings, "appearance/terminalFontSize", a.terminalFontSize, d.terminalFontSize);
    store(settings, "appearance/terminalTextColor", colorName(a.terminalText), colorName(d.terminalText));
    store(settings, "appearance/terminalBackgroundColor", colorName(a.terminalBackground),
          colorName(d.terminalBackground));
}
