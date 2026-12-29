#pragma once

#include <QString>
#include <QVector>

struct NumberCandidate
{
    QString code;
    QString author;
    QString commentId;
    QString text;
    bool isChannelOwner = false;
    bool isStandalone = false;

    int rank() const
    {
        return (isChannelOwner ? 100 : 0) + (isStandalone ? 20 : 0);
    }
};

struct VideoResult
{
    QString input;
    QString videoId;
    QString title;
    QString ownerChannelId;
    QString error;
    QVector<NumberCandidate> candidates;
    int commentsScanned = 0;
    int pagesScanned = 0;
    bool pagesLimited = false;
    bool fetched = false;
    bool cancelled = false;

    QString confirmedCode;
    QString confirmedCommentId;
    QString confirmationSource; // "API 후보" or "수동 입력"

    bool isConfirmed() const { return !confirmedCode.isEmpty(); }
};
