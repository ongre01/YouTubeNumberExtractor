#pragma once

#include "Models.h"

#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <functional>

class QNetworkReply;

class YouTubeApiClient : public QObject
{
    Q_OBJECT

public:
    explicit YouTubeApiClient(QObject *parent = nullptr);
    void setApiKey(const QString &key);
    void start(const QString &videoId, int maxCommentPages);
    void cancel();
    bool busy() const;
    void testApiKey();

signals:
    void progress(const QString &description);
    void videoFinished(const VideoResult &result);
    void cancelled();
    void apiKeyTestFinished(bool success, const QString &message);

private:
    using JsonCallback = std::function<void(const QJsonObject &, const QString &)>;
    void getJson(const QString &endpoint, const QList<QPair<QString, QString>> &parameters,
                 JsonCallback callback);
    void fetchMetadata();
    void fetchCommentPage(const QString &pageToken);
    void finish(const QString &error = QString());

    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QString m_apiKey;
    VideoResult m_result;
    int m_maxCommentPages = 3;
    bool m_busy = false;
    bool m_cancelRequested = false;
};
