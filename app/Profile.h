#pragma once

#include <QString>

struct Profile {
    enum class Auth { Password, KeyFile, Agent };

    QString id; // stable identifier, generated when the profile is created
    QString name;
    QString host;
    int port = 22;
    QString user;
    Auth auth = Auth::Password;
    QString keyPath;     // Auth::KeyFile
    QString startFolder; // empty: the user's home folder on the server
    bool sudoFiles = false; // run every SFTP server through sudo -i

    QString label() const { return user + '@' + host; }
};
