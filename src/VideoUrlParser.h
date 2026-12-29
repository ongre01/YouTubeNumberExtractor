#pragma once

#include <QString>

namespace VideoUrlParser
{
QString extractId(const QString &input);
QString videoUrl(const QString &videoId);
QString commentUrl(const QString &videoId, const QString &commentId);
}
