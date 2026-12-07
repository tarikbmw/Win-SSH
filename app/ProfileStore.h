#pragma once

#include "Profile.h"

#include <QList>

// Reads and writes the server profiles as JSON. The file is in the profiles
// folder chosen in the settings (by default the application data folder).
// Passwords and passphrases are never stored.
namespace ProfileStore {

QString dataFolder(); // the application data folder; created if missing
QString filePath();   // profiles.json
QString knownHostsPath();
QString settingsPath(); // application settings, INI format

QList<Profile> load();
// Returns false and sets *error if the file cannot be written.
bool save(const QList<Profile>& profiles, QString* error);

}
