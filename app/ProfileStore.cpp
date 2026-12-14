#include "ProfileStore.h"

#include "AppSettings.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

QString authToString(Profile::Auth auth)
{
    switch (auth) {
    case Profile::Auth::KeyFile:
        return QStringLiteral("key");
    case Profile::Auth::Agent:
        return QStringLiteral("agent");
    case Profile::Auth::Password:
        break;
    }
    return QStringLiteral("password");
}

Profile::Auth authFromString(const QString& text)
{
    if (text == QLatin1String("key"))
        return Profile::Auth::KeyFile;
    if (text == QLatin1String("agent"))
        return Profile::Auth::Agent;
    return Profile::Auth::Password;
}

} // namespace

QString ProfileStore::dataFolder()
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(folder);
    return folder;
}

QString ProfileStore::filePath()
{
    return AppSettings::profilesFolder() + QStringLiteral("/profiles.json");
}

QString ProfileStore::knownHostsPath()
{
    return dataFolder() + QStringLiteral("/known_hosts");
}

QString ProfileStore::settingsPath()
{
    return dataFolder() + QStringLiteral("/settings.ini");
}

QList<Profile> ProfileStore::load()
{
    QList<Profile> profiles;
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly))
        return profiles;

    const QJsonArray array = QJsonDocument::fromJson(file.readAll()).object().value("profiles").toArray();
    for (const QJsonValue& value : array) {
        const QJsonObject o = value.toObject();
        Profile p;
        p.id = o.value("id").toString();
        p.name = o.value("name").toString();
        p.host = o.value("host").toString();
        p.port = o.value("port").toInt(22);
        p.user = o.value("user").toString();
        p.auth = authFromString(o.value("auth").toString());
        p.keyPath = o.value("keyPath").toString();
        p.startFolder = o.value("startFolder").toString();
        p.sudoFiles = o.value("sudoFiles").toBool(false);
        if (!p.id.isEmpty() && !p.host.isEmpty())
            profiles.append(p);
    }
    return profiles;
}

bool ProfileStore::save(const QList<Profile>& profiles, QString* error)
{
    QJsonArray array;
    for (const Profile& p : profiles) {
        QJsonObject o;
        o["id"] = p.id;
        o["name"] = p.name;
        o["host"] = p.host;
        o["port"] = p.port;
        o["user"] = p.user;
        o["auth"] = authToString(p.auth);
        o["keyPath"] = p.keyPath;
        o["startFolder"] = p.startFolder;
        o["sudoFiles"] = p.sudoFiles;
        array.append(o);
    }
    QJsonObject root;
    root["version"] = 1;
    root["profiles"] = array;

    // QSaveFile replaces the old file only after a complete write.
    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson()) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}
