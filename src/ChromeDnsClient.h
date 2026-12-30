#pragma once

#include <QJsonObject>
#include <QNetworkRequest>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

class ChromeDnsClient : public QObject
{
    Q_OBJECT

public:
    explicit ChromeDnsClient(QObject *parent = nullptr);
    ~ChromeDnsClient() override;

    static QString findShortcut();
    bool configure(const QString &shortcut, QString &error);
    void open(const QUrl &home);
    bool isReady() const { return !m_session.isEmpty(); }
    void get(const QNetworkRequest &request, int maxBytes);
    void stop();

signals:
    void ready();
    void received(const QUrl &url, int status, const QByteArray &body, const QString &error);
    void failed(const QString &error);

private:
    void send(const QString &method, const QJsonObject &params = {});
    void readMessages();
    void handleMessage(const QJsonObject &message);
    void readResponse(const QJsonObject &params);
    void readChunk();
    void finish(int status, const QString &error = {});
    void fail(const QString &error);

    QTemporaryDir m_profile;
    QProcess m_process;
    QTimer m_timeout;
    QByteArray m_buffer;
    QString m_session;
    int m_id = 0;
    QString m_method;
    QUrl m_url;
    int m_redirectsLeft = 0;
    int m_maxBytes = 0;
    QString m_requestId;
    QString m_stream;
    QByteArray m_body;
};
