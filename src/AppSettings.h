#pragma once

#include <QString>

class QSettings;

struct AppSettingsData
{
    QString youtubeUrls;
    QString apiKey;
    int commentPages = 3;
};

// URL and page count are regular INI values. On Windows the API key is
// protected with user-scoped Windows DPAPI before it is written to the INI.
// On other platforms the API key is deliberately not persisted.
class AppSettings
{
public:
    static AppSettingsData load(QSettings &settings, QString *warning = nullptr);
    static bool save(QSettings &settings, const AppSettingsData &data,
                     QString *error = nullptr);
};
