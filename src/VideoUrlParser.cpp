#include "VideoUrlParser.h"

#include <QStringList>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

namespace
{
bool validId(const QString &value)
{
    static const QRegularExpression re("^[A-Za-z0-9_-]{11}$");
    return re.match(value).hasMatch();
}
}

QString VideoUrlParser::extractId(const QString &input)
{
    const QString value = input.trimmed();
    if (validId(value))
        return value;

    const QUrl url(value);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https"))
        return {};

    const QString host = url.host().toLower();
    if (host == "youtu.be" || host == "www.youtu.be")
    {
        const QString id = url.path().split('/', Qt::SkipEmptyParts).value(0);
        return validId(id) ? id : QString();
    }

    if (host != "youtube.com" && host != "www.youtube.com"
        && host != "m.youtube.com" && host != "music.youtube.com"
        && host != "www.youtube-nocookie.com" && host != "youtube-nocookie.com")
        return {};

    if (url.path() == "/watch")
    {
        const QString id = QUrlQuery(url).queryItemValue("v");
        return validId(id) ? id : QString();
    }

    const QStringList parts = url.path().split('/', Qt::SkipEmptyParts);
    if (parts.size() == 2 && (parts[0] == "shorts" || parts[0] == "live" || parts[0] == "embed"))
        return validId(parts[1]) ? parts[1] : QString();

    return {};
}

QString VideoUrlParser::videoUrl(const QString &videoId)
{
    return QStringLiteral("https://www.youtube.com/watch?v=") + videoId;
}

QString VideoUrlParser::commentUrl(const QString &videoId, const QString &commentId)
{
    QUrl url(videoUrl(videoId));
    QUrlQuery query(url);
    if (!commentId.isEmpty())
        query.addQueryItem("lc", commentId);
    url.setQuery(query);
    return url.toString();
}
