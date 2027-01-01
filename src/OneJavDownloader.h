#pragma once

#include "Models.h"
#include "PageLoader.h"
#include "RunLog.h"

#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <utility>

class ChromeWindow;
class QNetworkAccessManager;
class QNetworkReply;

class OneJavDownloader : public QObject
{
    Q_OBJECT

public:
    explicit OneJavDownloader(QNetworkAccessManager &network, QObject *parent = nullptr,
                              const QUrl &site = QUrl(QStringLiteral("https://onejav.com/")));
    // With a loader the app reads the site in its own browser window. With a Chrome window
    // the batch is semi-automatic: the user downloads and the app saves. With neither the
    // app requests the pages itself.
    bool start(const QVector<VideoResult> &results, const QString &directory, QString &error,
               ChromeWindow *chrome = nullptr, PageLoader *loader = nullptr);
    bool busy() const { return !m_pending.isEmpty(); }
    void cancel();

    // Controls of a batch that has a window: skip() for both kinds, the others for Chrome.
    void skip();
    void reopen();
    void acceptFile();

    // A request that fails for a passing reason is made again after a rest, at most this many
    // times. A Chrome batch has no requests of the app to repeat.
    void setRetryPolicy(int retries, int delayMs) { m_retryLimit = retries; m_retryDelayMs = delayMs; }
    int retryLimit() const { return m_retryLimit; }
    int retryDelayMs() const { return m_retryDelayMs; }

    void setLogDirectory(const QString &directory) { m_logDirectory = directory; }
    QString logPath() const { return m_log.path(); }
    QString stopReason() const { return m_stopReason; }
    // One entry for each number of the last batch, complete when finished() is sent.
    QVector<NumberResult> numberResults() const { return m_numbers; }

signals:
    void progress(int done, int total, const QString &description);
    void manualStep(const QString &number, int index, int total);
    void manualNotice(const QString &message, bool canAccept);
    void finished(int saved, int skipped, int failed, bool cancelled, const QStringList &details);

private:
    void nextNumber();
    void request();
    void openSearchPage();
    void checkDownloads();
    QStringList downloadedFiles() const;
    void takeFile(const QString &path);
    void notice(const QString &message, bool canAccept);
    void log(const QString &message);
    void abortRequest();
    void takeResult(const PageResult &result);
    void readSearchPage(const QUrl &pageUrl, const QByteArray &body);
    void saveTorrent(const QByteArray &body, const QString &name);
    void nextFile();
    QUrl searchUrl() const;
    int received() const { return int(m_savedPaths.size()); }
    QString failureText() const;
    NumberResult numberResult(NumberResult::Status status) const;
    bool retry(Failure failure, const QString &reason);
    void fail(Failure failure, const QString &reason, bool stopBatch = false, bool permanent = false);
    void complete(NumberResult::Status status, const QString &message, Failure failure = Failure::None);
    void finish(bool cancelled);

    QNetworkAccessManager &m_network;
    const QUrl m_site;
    QNetworkReply *m_reply = nullptr;
    ChromeWindow *m_chrome = nullptr;
    PageLoader *m_loader = nullptr;
    QMap<Failure, int> m_failures;
    QTimer m_poll;
    QStringList m_ignored;
    QHash<QString, qint64> m_sizes;
    QString m_held;
    RunLog m_log;
    QString m_logDirectory;
    QString m_stopReason;
    int m_retryLimit = 10;
    int m_retryDelayMs = 60000;
    QTimer m_timer; // starts the next request, also after the rest before a retry
    QElapsedTimer m_lastRequest;
    QDir m_directory;
    QStringList m_pending;
    int m_saved = 0;
    int m_failed = 0;
    QStringList m_details;
    QVector<NumberResult> m_numbers;

    // The number in progress.
    QMap<std::pair<QString, QString>, QUrl> m_posts; // matching downloads by post and file name
    QList<QUrl> m_matches;    // the same downloads, in the order they are fetched
    QUrl m_download;          // empty while the app is still searching
    int m_page = 1;
    int m_file = 0;           // which of m_matches is being fetched
    int m_retries = 0;        // retries of the request in progress
    QStringList m_savedPaths; // files this batch saved
    QStringList m_errors;
    Failure m_failure = Failure::None;
};
