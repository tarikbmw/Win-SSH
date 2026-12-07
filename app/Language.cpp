#include "Language.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>

const char* const Language::kDefaultCode = "en";

namespace {

const char kFolder[] = ":/lang";

struct Pack {
    QString code;
    QString name;
    QHash<QString, QString> messages;
};

struct State {
    bool loaded = false;
    Pack english; // base texts
    Pack current; // empty messages while English is current
};

State& state()
{
    static State s;
    return s;
}

bool readPack(const QString& code, Pack* pack)
{
    QFile file(QStringLiteral("%1/%2.json").arg(QLatin1String(kFolder), code));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject messages = root.value("messages").toObject();
    if (messages.isEmpty())
        return false;

    pack->code = code;
    pack->name = root.value("name").toString(code);
    pack->messages.clear();
    for (auto it = messages.begin(); it != messages.end(); ++it)
        pack->messages.insert(it.key(), it.value().toString());
    return true;
}

void ensureLoaded()
{
    if (!state().loaded)
        Language::load(QLatin1String(Language::kDefaultCode));
}

} // namespace

bool Language::load(const QString& code)
{
    State& s = state();
    if (!s.loaded) {
        readPack(QLatin1String(kDefaultCode), &s.english);
        s.loaded = true;
    }

    s.current = Pack{};
    if (code == QLatin1String(kDefaultCode))
        return true;
    return readPack(code, &s.current);
}

QString Language::text(const char* id)
{
    ensureLoaded();
    const State& s = state();
    const QString key = QString::fromLatin1(id);
    auto it = s.current.messages.constFind(key);
    if (it != s.current.messages.constEnd())
        return it.value();
    it = s.english.messages.constFind(key);
    return it != s.english.messages.constEnd() ? it.value() : key;
}

QString Language::code()
{
    ensureLoaded();
    return state().current.messages.isEmpty() ? state().english.code : state().current.code;
}

QString Language::name()
{
    ensureLoaded();
    return state().current.messages.isEmpty() ? state().english.name : state().current.name;
}

QString Language::nameOf(const QString& code)
{
    QFile file(QStringLiteral("%1/%2.json").arg(QLatin1String(kFolder), code));
    if (!file.open(QIODevice::ReadOnly))
        return code;
    return QJsonDocument::fromJson(file.readAll()).object().value("name").toString(code);
}

QStringList Language::availableCodes()
{
    QStringList codes;
    const QStringList files = QDir(QLatin1String(kFolder)).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString& file : files)
        codes << file.chopped(5);
    return codes;
}
