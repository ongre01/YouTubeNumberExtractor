#include "ChromeWindow.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <utility>

// The profile lives as long as the Chrome process that uses it.
class ChromeSession final : public QProcess
{
public:
    using QProcess::QProcess;
    ~ChromeSession() override
    {
        if (state() != NotRunning && !waitForFinished(1500))
        {
            kill();
            waitForFinished(1000);
        }
        // Chrome's child processes can hold files for a moment after the browser exits.
        for (int attempt = 0; attempt < 10 && !profile.remove(); ++attempt)
            QThread::msleep(200);
    }
    QTemporaryDir profile{QDir::temp().filePath(QStringLiteral("OneJav-Chrome-XXXXXX"))};
};

namespace
{
bool writeJson(const QString &path, const QJsonObject &object, QString &error)
{
    const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit())
        return true;
    error = QStringLiteral("Chrome 임시 프로필 설정 실패: %1").arg(file.errorString());
    return false;
}

QString userDataArgument(const ChromeSession &session)
{
    return QStringLiteral("--user-data-dir=") + QDir::toNativeSeparators(session.profile.path());
}
}

ChromeWindow::ChromeWindow(QObject *parent)
    : QObject(parent)
{
}

ChromeWindow::~ChromeWindow()
{
    ChromeWindow::close();
}

QString ChromeWindow::findExecutable()
{
#ifdef Q_OS_WIN
    QStringList paths;
    const auto addPath = [&paths](const char *variable)
    {
        const QString base = qEnvironmentVariable(variable);
        if (!base.isEmpty())
            paths << QDir(base).filePath(QStringLiteral("Google/Chrome/Application/chrome.exe"));
    };
    addPath("LOCALAPPDATA");
    for (const QString &root : {QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKEY_LOCAL_MACHINE")})
    {
        const QSettings key(root + QStringLiteral("\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe"),
                            QSettings::NativeFormat);
        paths << key.value(".").toString().remove('"');
    }
    addPath("ProgramW6432");
    addPath("ProgramFiles");
    addPath("ProgramFiles(x86)");
    for (const auto &path : paths)
    {
        if (QDir::isAbsolutePath(path) && QFileInfo(path).isFile())
            return path;
    }
    return {};
#else
    return QStandardPaths::findExecutable(QStringLiteral("google-chrome"));
#endif
}

bool ChromeWindow::createSession(QString &error)
{
    auto *session = new ChromeSession(this);
    const auto discard = [&]()
    {
        delete session;
        return false;
    };
    const QDir profile(session->profile.path());
    if (!session->profile.isValid() || !profile.mkpath(QStringLiteral("Default"))
        || !profile.mkpath(QStringLiteral("downloads")))
    {
        error = QStringLiteral("Chrome 임시 프로필 생성 실패: %1").arg(session->profile.errorString());
        return discard();
    }

    const QString downloads = QDir::toNativeSeparators(profile.filePath(QStringLiteral("downloads")));
    const QJsonObject dns{{"mode", "secure"}, {"templates", "https://chrome.cloudflare-dns.com/dns-query"}};
    const QJsonObject preferences{
        {"download", QJsonObject{{"default_directory", downloads}, {"prompt_for_download", false},
                                 {"directory_upgrade", true}}},
        {"savefile", QJsonObject{{"default_directory", downloads}}}};
    if (!writeJson(profile.filePath(QStringLiteral("Local State")), {{"dns_over_https", dns}}, error)
        || !writeJson(profile.filePath(QStringLiteral("Default/Preferences")), preferences, error))
        return discard();

    // Chrome logs to stderr; nobody reads it.
    session->setStandardOutputFile(QProcess::nullDevice());
    session->setStandardErrorFile(QProcess::nullDevice());
    connect(session, &QProcess::finished, this, &ChromeWindow::closedByUser);
    m_session = session;
    return true;
}

bool ChromeWindow::open(const QUrl &url, QString &error)
{
    const QString chrome = findExecutable();
    if (chrome.isEmpty())
    {
        error = QStringLiteral("Google Chrome을 찾지 못했습니다. Chrome을 설치한 뒤 다시 시도하세요.");
        return false;
    }
    const QString address = url.toString(QUrl::FullyEncoded);
    if (m_session && m_session->state() != QProcess::NotRunning)
    {
        // A second launch with the same profile hands the address to the running window.
        if (QProcess::startDetached(chrome, {userDataArgument(*m_session), address}))
            return true;
        error = QStringLiteral("Chrome에 검색 페이지를 열지 못했습니다.");
        return false;
    }
    if (!m_session && !createSession(error))
        return false;

    QStringList arguments{userDataArgument(*m_session), "--no-first-run", "--no-default-browser-check",
                          "--disable-background-mode",
                          // Wait for the HTTPS record, which carries the key that encrypts the site name.
                          "--enable-features=UseDnsHttpsSvcb:UseDnsHttpsSvcbEnforceSecureResponse/true"};
    arguments << extraArguments() << address;
    m_session->start(chrome, arguments);
    if (m_session->waitForStarted(5000))
        return true;
    error = QStringLiteral("Chrome 실행 오류: %1").arg(m_session->errorString());
    return false;
}

QString ChromeWindow::downloadDirectory() const
{
    return m_session ? m_session->profile.filePath(QStringLiteral("downloads")) : QString();
}

QString ChromeWindow::version() const
{
    if (!m_session)
        return {};
    QFile file(m_session->profile.filePath(QStringLiteral("Last Version")));
    return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll().trimmed()) : QString();
}

void ChromeWindow::close()
{
    if (!m_session)
        return;
    ChromeSession *session = std::exchange(m_session, nullptr);
    disconnect(session, nullptr, this, nullptr);
    if (session->state() == QProcess::NotRunning)
    {
        delete session;
        return;
    }
    // Ask Chrome's windows to close and force it only if it stays.
    connect(session, &QProcess::finished, session, [session]()
    {
        QTimer::singleShot(500, session, &QObject::deleteLater);
    });
    session->terminate();
    QTimer::singleShot(3000, session, &QProcess::kill);
}
