#include "TorrentReport.h"

#include "VideoUrlParser.h"

#include <QHash>
#include <algorithm>

namespace
{
QString describe(const NumberResult &result)
{
    QString text;
    switch (result.status)
    {
    case NumberResult::Status::Saved: text = QStringLiteral("저장"); break;
    case NumberResult::Status::Existing: text = QStringLiteral("이미 있음"); break;
    case NumberResult::Status::NoLink: return QStringLiteral("링크 없음");
    case NumberResult::Status::Skipped: text = QStringLiteral("건너뜀"); break;
    case NumberResult::Status::Failed: text = QStringLiteral("실패 - ") + result.error; break;
    case NumberResult::Status::NotRun: text = QStringLiteral("중단되어 처리하지 못함"); break;
    }
    if (result.done())
    {
        if (result.files > 1)
            text += QStringLiteral(" (파일 %1개)").arg(result.files);
    }
    else if (result.files > 0)
    {
        text += result.expected > 0
            ? QStringLiteral(" (파일 %1개 중 %2개 받음)").arg(result.expected).arg(result.files)
            : QStringLiteral(" (파일 %1개 받음)").arg(result.files);
    }
    return text;
}
}

TorrentReport::Report TorrentReport::build(const QVector<VideoResult> &results,
                                           const QVector<NumberResult> &numbers)
{
    QHash<QString, NumberResult> byNumber;
    for (const NumberResult &number : numbers)
        byNumber.insert(number.number, number);

    Report report;
    for (const VideoResult &result : results)
    {
        Entry entry;
        entry.url = result.input;
        entry.key = lineKey(result.input);
        entry.title = result.title.isEmpty() ? result.input : result.title;
        // A lookup that failed or stopped may have missed numbers.
        bool complete = result.error.isEmpty() && !result.cancelled && !result.candidates.isEmpty();
        entry.retry = !result.error.isEmpty() || result.cancelled;
        if (!result.error.isEmpty())
            entry.notes << QStringLiteral("오류: %1").arg(result.error);
        else if (result.cancelled)
            entry.notes << QStringLiteral("YouTube 조회 중단");
        else if (result.candidates.isEmpty())
        {
            entry.notes << (result.pagesLimited ? QStringLiteral("품번 후보 없음 (댓글 일부만 조회)")
                                                : QStringLiteral("품번 후보 없음"));
        }

        int files = 0;
        QSet<QString> seen;
        for (const NumberCandidate &candidate : result.candidates)
        {
            const QString code = digitsOf(candidate.code);
            if (seen.contains(code))
                continue;
            seen.insert(code);
            const NumberResult number = byNumber.value(code); // not run when missing
            files += number.files;
            complete = complete && number.done();
            entry.retry = entry.retry || (!number.done() && number.status != NumberResult::Status::NoLink);
            entry.notes << QStringLiteral("%1: %2").arg(code, describe(number));
        }
        (complete ? report.received : files > 0 ? report.partial : report.failed) << entry;
    }
    for (auto *list : {&report.received, &report.partial, &report.failed})
        std::stable_partition(list->begin(), list->end(), [](const Entry &entry) { return entry.retry; });
    return report;
}

QString TorrentReport::lineKey(const QString &line)
{
    const QString text = line.trimmed();
    const QString id = VideoUrlParser::extractId(text);
    return id.isEmpty() ? text : id;
}

QString TorrentReport::withoutLines(const QString &text, const QSet<QString> &keys)
{
    QStringList kept;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &line : lines)
    {
        const QString key = lineKey(line);
        if (key.isEmpty() || !keys.contains(key))
            kept << line;
    }
    return kept.join(QLatin1Char('\n'));
}
