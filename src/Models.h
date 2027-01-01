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
};

// What happened to one number of a .torrent batch.
struct NumberResult
{
    enum class Status
    {
        Saved,    // the batch saved its files
        Existing, // every file was already in the folder
        NoLink,   // the site has no download for the number
        Skipped,  // the user skipped it
        Failed,   // a file did not arrive or could not be saved
        NotRun    // the batch ended before it was done
    };

    QString number;
    Status status = Status::NotRun;
    int files = 0;    // files of the number that are in the folder
    int expected = 0; // files the site lists for it; 0 when the app does not know
    QString error;    // why files of the number failed

    bool done() const { return status == Status::Saved || status == Status::Existing; }
};

// A candidate code without its optional trailing underscore.
inline QString digitsOf(QString code)
{
    if (code.endsWith(QLatin1Char('_')))
        code.chop(1);
    return code;
}
