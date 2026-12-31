#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>
#include <functional>

class ChromeCdpClient : public QObject
{
    Q_OBJECT

public:
    explicit ChromeCdpClient(QObject *parent = nullptr);
    ~ChromeCdpClient() override;

    void start(const QUrl &home);
    void confirm();
    bool isReady() const { return m_state == State::Ready; }
    void get(const QUrl &url);
    void stop();

signals:
    void confirmationRequired();
    void ready();
    void response(const QUrl &url, int status, const QByteArray &body, const QString &error);
    void failed(const QString &reason);

protected:
    virtual QString launchChrome(const QString &directory);

private:
    class Browser;
    enum class State { Idle, Connecting, Opening, Rendering, Waiting, Checking, Ready, Receiving };
    using Callback = std::function<void(const QJsonObject &)>;
    struct Command
    {
        QString method;
        Callback callback;
    };

    void discover();
    void attach(const QJsonObject &result);
    void checkFrame();
    void send(const QString &method, const QJsonObject &params = {}, Callback callback = {});
    void message(const QString &text);
    void navigate(const QUrl &url);
    void paused(const QJsonObject &params);
    void readChunk();
    void endRequest(int status, const QString &error = {});
    void releaseResponse();
    void fail(const QString &reason);

    Browser *m_browser = nullptr;
    QWebSocket m_socket;
    QTimer m_discovery;
    QTimer m_timeout;
    State m_state = State::Idle;
    int m_nextId = 0;
    QHash<int, Command> m_commands;
    QString m_session;
    QString m_frame;
    QUrl m_home;
    QUrl m_url;
    int m_redirects = 0;
    QString m_paused;
    QString m_stream;
    qint64 m_expectedBytes = -1;
    QByteArray m_body;
};
