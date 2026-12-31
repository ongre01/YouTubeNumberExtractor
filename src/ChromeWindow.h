#pragma once

#include <QObject>
#include <QStringList>
#include <QUrl>

class ChromeSession;

// A Chrome window with a throw-away profile that the user operates by hand.
// There is no remote debugging: the site's human check rejects a controlled browser,
// so the app only opens pages and reads what Chrome downloads.
class ChromeWindow : public QObject
{
    Q_OBJECT

public:
    explicit ChromeWindow(QObject *parent = nullptr);
    ~ChromeWindow() override;

    static QString findExecutable();

    virtual bool open(const QUrl &url, QString &error);
    virtual QString downloadDirectory() const;
    virtual QString version() const;
    virtual void close();

signals:
    void closedByUser();

protected:
    virtual QStringList extraArguments() const { return {}; }

private:
    bool createSession(QString &error);

    ChromeSession *m_session = nullptr;
};
