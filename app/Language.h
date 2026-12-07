#pragma once

#include <QString>
#include <QStringList>

// User-visible texts, looked up by id from a language pack.
//
// A pack is a JSON file in the resources (resources/lang/<code>.json):
//   { "code": "en", "name": "English", "messages": { "<id>": "<text>", ... } }
// Texts may contain %1, %2 ... placeholders, filled in with QString::arg().
//
// English is the base pack: it is always loaded, and any id that another
// pack does not contain falls back to the English text.
class Language {
public:
    static const char* const kDefaultCode; // "en"

    // Makes the given language current. Returns false if there is no such
    // pack; English is then used.
    static bool load(const QString& code);

    // Text for the id in the current language. An unknown id is returned
    // as it is, so a missing text is easy to spot on screen.
    static QString text(const char* id);

    static QString code(); // of the current language
    static QString name(); // of the current language, e.g. "English"
    // Display name of any pack, e.g. "English" for "en"; the code itself if there is no such pack.
    static QString nameOf(const QString& code);
    // Codes of all packs in the resources.
    static QStringList availableCodes();
};
