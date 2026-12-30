#pragma once

#include "Models.h"

#include <QDir>
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

class OneJavDownloader : public QObject
{
    Q_OBJECT

public:
    explicit OneJavDownloader(QNetworkAccessManager &network, QObject *parent = nullptr);
    bool start(const QVector<VideoResult> &results, const QString &directory, QString &error);
    bool busy() const { return !m_pending.isEmpty(); }
    void choose(int index);
    void cancel();

signals:
    void progress(int done, int total, const QString &description);
    void selectionRequired(const QString &number, const QStringList &choices);
    void finished(int saved, int skipped, int failed, bool cancelled, const QStringList &details);

private:
    enum class Outcome { Saved, Skipped, Failed };

    void nextNumber();
    void request();
    void abortRequest();
    void readSearchPage(const QUrl &pageUrl, const QByteArray &body);
    void saveTorrent(const QByteArray &body);
    QString filePath() const;
    void complete(Outcome outcome, const QString &message);
    void finish(bool cancelled);

    QNetworkAccessManager &m_network;
    QNetworkReply *m_reply = nullptr;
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
