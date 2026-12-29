#include "CommentAnalyzer.h"

#include <QStringList>
#include <QRegularExpression>
#include <QSet>

QVector<NumberCandidate> CommentAnalyzer::extract(const QString &text, const QString &author,
                                                  const QString &commentId, bool isChannelOwner)
{
    // Numbers may be 7 or 8 digits with an optional trailing underscore.
    // Reject numeric fragments of larger tokens and skip web links to avoid URL IDs.
    static const QRegularExpression codeRegex(
        QStringLiteral("(?<![A-Za-z0-9_])([0-9]{7,8}_?)(?![A-Za-z0-9_])"));
    static const QRegularExpression standaloneRegex(QStringLiteral("^[0-9]{7,8}_?$"));

    QVector<NumberCandidate> result;
    QSet<QString> seen;
    const QStringList lines = text.split(QRegularExpression("[\\r\\n]+"));
    for (const QString &rawLine : lines)
    {
        const QString line = rawLine.trimmed();
        if (line.startsWith("http://", Qt::CaseInsensitive)
            || line.startsWith("https://", Qt::CaseInsensitive))
            continue;

        auto iterator = codeRegex.globalMatch(line);
        while (iterator.hasNext())
        {
            const QString code = iterator.next().captured(1);
            if (seen.contains(code))
                continue;
            seen.insert(code);

            NumberCandidate candidate;
            candidate.code = code;
            candidate.author = author;
            candidate.commentId = commentId;
            candidate.text = text;
            candidate.isChannelOwner = isChannelOwner;
            candidate.isStandalone = standaloneRegex.match(line).hasMatch();
            result.append(candidate);
        }
    }
    return result;
}
