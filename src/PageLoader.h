#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

// Why an item was not saved. The run log counts these for later analysis.
enum class Failure
{
    None,
    Connection, // the network or the server could not be reached
    Challenge,  // the site's human check came back again and again
    Blocked,    // the site refused the request
    RateLimit,  // HTTP 429
    PageFormat, // the site's addresses or pages are not what the app expects
    SearchRange, // more result pages than the app reads
    Download,   // the file did not arrive
    Save,       // the file could not be written
    Engine      // the browser engine failed
};

// The failure an HTTP error status stands for; status 0 means there was no answer.
inline Failure failureOfStatus(int status)
{
    if (status == 429)
        return Failure::RateLimit;
    if (status == 401 || status == 403 || status == 451)
        return Failure::Blocked;
    if (status >= 400 && status < 500)
        return Failure::PageFormat;
    return Failure::Connection;
}

struct PageResult
{
    QUrl url;        // where the answer came from
    QByteArray body; // a page's HTML or a file's bytes
    Failure failure = Failure::None;
    QString error;          // set with a failure
    bool stopBatch = false; // the next items would fail too
    bool permanent = false; // the same request would fail the same way again
};

// Loads one address at a time for a .torrent batch.
class PageLoader : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // Each load ends with one finished() signal unless abort() comes first. The signal
    // always comes later, never from inside the call.
    virtual void loadPage(const QUrl &url) = 0;
    virtual void loadFile(const QUrl &url) = 0;
    virtual void setStatus(const QString &text) = 0;
    virtual void abort() = 0;
    virtual void close() = 0;

signals:
    void finished(const PageResult &result);
    void logLine(const QString &line);
    void skipRequested();
    void stopRequested();
};
