#pragma once

#include "Models.h"
#include <QVector>

namespace CommentAnalyzer
{
QVector<NumberCandidate> extract(const QString &text, const QString &author,
                                  const QString &commentId, bool isChannelOwner);
}
