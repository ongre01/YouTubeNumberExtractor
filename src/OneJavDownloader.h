#pragma once

#include "Models.h"
#include "PageLoader.h"
#include "RunLog.h"

#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>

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
    void choose(int index);
    void cancel();

    // Controls of a batch that has a window: skip() for both kinds, the others for Chrome.
    void skip();
    void reopen();
    void acceptFile();

    void setLogDirectory(const QString &directory) { m_logDirectory = directory; }
    QString logPath() const { return m_log.path(); }
    QString stopReason() const { return m_stopReason; }

signals:
    void progress(int done, int total, const QString &description);
    void selectionRequired(const QString &number, const QStringList &choices);
    void manualStep(const QString &number, int index, int total);
    void manualNotice(const QString &message, bool canAccept);
    void finished(int saved, int skipped, int failed, bool cancelled, const QStringList &details);

private:
    enum class Outcome { Saved, Skipped, Failed };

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
    void saveTorrent(const QByteArray &body);
    QUrl searchUrl() const;
    QString filePath() const;
    void fail(Failure failure, const QString &message, bool stopBatch = false);
    void complete(Outcome outcome, const QString &message, Failure failure = Failure::None);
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
    QTimer m_timer;
    QElapsedTimer m_lastRequest;
    QDir m_directory;
    QStringList m_pending;
    QList<QUrl> m_matches;
    QUrl m_download;
    int m_page = 1;
    int m_saved = 0;
    int m_failed = 0;
    QStringList m_details;
};
