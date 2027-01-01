#pragma once

#include "PageLoader.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QSet>
#include <QTimer>

class QWebEngineDownloadRequest;
class QWebEngineLoadingInfo;
class QWidget;

// Shows the site in the app's own Chromium window. The user passes the site's human
// check by hand; the app reads the pages and saves the files.
class WebEngineLoader : public PageLoader
{
    Q_OBJECT

public:
    // checkUrl is read once per window to record how the connection is encrypted;
    // an empty address skips the check.
    explicit WebEngineLoader(QObject *parent = nullptr, const QUrl &checkUrl = defaultCheckUrl());
    ~WebEngineLoader() override;

    static QUrl defaultCheckUrl();

    void loadPage(const QUrl &url) override;
    void loadFile(const QUrl &url) override;
    void setStatus(const QString &text) override;
    void abort() override;
    void close() override;

    void setTimeout(int milliseconds) { m_timer.setInterval(milliseconds); }
    QWidget *window() const;

protected:
    virtual void present(QWidget &window);
    virtual void attract(QWidget &window); // the user has to act
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    class Page;
    struct Session;
    enum class State { Idle, Checking, Loading, Challenged, Reading, Downloading };

    void open();
    void start(const QUrl &url, bool file);
    void startTarget();
    void navigate(const QUrl &url);
    bool allows(const QUrl &url, bool redirect);
    bool matches(const QUrl &url) const;
    void onLoadingChanged(const QWebEngineLoadingInfo &info);
    void onChecked(bool loaded);
    void onChallenge(int status);
    void onPage(const QUrl &url);
    void onDownloadRequested(QWebEngineDownloadRequest *download);
    void onDownloadState(QWebEngineDownloadRequest *download);
    void onTimeout();
    void logPassedCheck();
    void logScriptError(const QString &message, int line, const QString &source);
    void succeed(const QUrl &url, const QByteArray &body);
    void fail(Failure failure, const QString &error, bool stopBatch = false, bool permanent = false);
    void deliver(const PageResult &result);
    void showNotice(const QString &text);
    void log(const QString &line);

    const QUrl m_checkUrl;
    Session *m_session = nullptr; // the window, its profile and its download folder
    QPointer<QWebEngineDownloadRequest> m_download;
    QString m_statusText;
    QTimer m_timer;
    QElapsedTimer m_clock;
    QElapsedTimer m_challengeClock;
    State m_state = State::Idle;
    QUrl m_target;
    QUrl m_current;
    QUrl m_redirect;
    QUrl m_rejected;
    bool m_wantFile = false;
    bool m_checked = false;
    int m_challenges = 0;
    QSet<QString> m_seenErrors;
    int m_blockedMoves = 0;
    int m_generation = 0; // answers of an earlier load are dropped
};
