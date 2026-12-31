#include "ChromeCdpClient.h"
#include "OneJavDownloader.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>
#include <utility>

namespace
{
QString chromePath()
{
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
}

QString headerValue(const QJsonArray &headers, const QString &name)
{
    for (const auto &value : headers)
    {
        const auto header = value.toObject();
        if (header.value("name").toString().compare(name, Qt::CaseInsensitive) == 0)
            return header.value("value").toString().trimmed();
    }
    return {};
}
}

// Keep the profile alive until this batch's Chrome process has released its files.
class ChromeCdpClient::Browser final : public QProcess
{
public:
    using QProcess::QProcess;
    ~Browser() override
    {
        if (state() != NotRunning && !waitForFinished(1500))
        {
            kill();
            waitForFinished(1000);
        }
    }
    QTemporaryDir profile{QDir::temp().filePath(QStringLiteral("OneJav-CDP-XXXXXX"))};
};

ChromeCdpClient::ChromeCdpClient(QObject *parent) : QObject(parent)
{
    m_discovery.setSingleShot(true);
    m_discovery.setInterval(100);
    connect(&m_discovery, &QTimer::timeout, this, &ChromeCdpClient::discover);
    m_timeout.setSingleShot(true);
    m_timeout.setTimerType(Qt::PreciseTimer);
    m_timeout.setInterval(OneJav::timeoutMs);
    connect(&m_timeout, &QTimer::timeout, this, [this]()
    {
        if (m_state == State::Receiving)
            endRequest(0, QStringLiteral("Chrome 응답 시간 초과"));
        else
            fail(QStringLiteral("Chrome 시작, CDP 연결 또는 첫 화면 접속 시간 초과"));
    });
    m_socket.setProxy(QNetworkProxy::NoProxy);
    connect(&m_socket, &QWebSocket::connected, this, [this]()
    {
        send("Browser.setDownloadBehavior", {{"behavior", "deny"}},
             [this](const QJsonObject &) { discover(); });
    });
    connect(&m_socket, &QWebSocket::stateChanged, this, [this](QAbstractSocket::SocketState state)
    {
        if (state == QAbstractSocket::UnconnectedState && m_state != State::Idle)
            fail(QStringLiteral("Chrome CDP 연결이 끊어졌습니다: %1").arg(m_socket.errorString()));
    });
    connect(&m_socket, &QWebSocket::textMessageReceived, this, &ChromeCdpClient::message);
}

ChromeCdpClient::~ChromeCdpClient()
{
    stop();
}

void ChromeCdpClient::start(const QUrl &home)
{
    if (m_state != State::Idle)
    {
        fail(QStringLiteral("이미 Chrome 연결이 진행 중입니다."));
        return;
    }
    m_state = State::Connecting;
    m_home = home;
    m_browser = new Browser(this);
    if (!m_browser->profile.isValid())
    {
        fail(QStringLiteral("Chrome 임시 프로필 생성 실패: %1").arg(m_browser->profile.errorString()));
        return;
    }
    const QJsonObject dns{{"mode", "secure"}, {"templates", "https://chrome.cloudflare-dns.com/dns-query"}};
    const auto data = QJsonDocument(QJsonObject{{"dns_over_https", dns}}).toJson(QJsonDocument::Compact);
    QSaveFile file(m_browser->profile.filePath(QStringLiteral("Local State")));
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
    {
        fail(QStringLiteral("Chrome 보안 DNS 설정 실패: %1").arg(file.errorString()));
        return;
    }
    connect(m_browser, &QProcess::errorOccurred, this, [this]()
    {
        fail(QStringLiteral("Chrome 실행 오류: %1").arg(m_browser->errorString()));
    });
    connect(m_browser, &QProcess::finished, this, [this]()
    {
        fail(QStringLiteral("작업 중 Chrome이 종료되었습니다."));
    });
    m_timeout.start();
    m_discovery.start();
    const QString error = launchChrome(m_browser->profile.path());
    if (!error.isEmpty())
        fail(error);
}

QString ChromeCdpClient::launchChrome(const QString &directory)
{
    const QString chrome = chromePath();
    if (chrome.isEmpty())
        return QStringLiteral("Google Chrome을 찾지 못했습니다. Chrome을 설치한 뒤 다시 시도하세요.");
    m_browser->start(chrome, {
        QStringLiteral("--user-data-dir=") + QDir::toNativeSeparators(directory),
        "--no-first-run", "--no-default-browser-check", "--disable-background-mode",
        "--remote-debugging-address=127.0.0.1", "--remote-debugging-port=0",
        "--new-window", "about:blank"
    });
    return {};
}

void ChromeCdpClient::discover()
{
    if (m_socket.isValid())
    {
        send("Target.getTargets", {}, [this](const QJsonObject &result) { attach(result); });
        return;
    }
    QFile file(m_browser->profile.filePath(QStringLiteral("DevToolsActivePort")));
    if (!file.exists() || !file.open(QIODevice::ReadOnly) || file.size() == 0)
    {
        m_discovery.start();
        return;
    }
    const int port = file.readLine(16).trimmed().toInt();
    const QString path = QString::fromLatin1(file.readLine(128).trimmed());
    static const QRegularExpression browserPath(QStringLiteral("\\A/devtools/browser/[0-9a-fA-F-]{36}\\z"));
    if (port < 1 || port > 65535 || !browserPath.match(path).hasMatch())
    {
        fail(QStringLiteral("Chrome이 생성한 CDP 연결 정보가 올바르지 않습니다."));
        return;
    }
    m_socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1%2").arg(port).arg(path)));
}

void ChromeCdpClient::attach(const QJsonObject &result)
{
    for (const auto &value : result.value("targetInfos").toArray())
    {
        const auto target = value.toObject();
        if (target.value("type") != "page" || target.value("url") != "about:blank")
            continue;
        send("Target.attachToTarget", {{"targetId", target.value("targetId")}, {"flatten", true}},
             [this](const QJsonObject &attached)
        {
            m_session = attached.value("sessionId").toString();
            if (m_session.isEmpty())
            {
                fail(QStringLiteral("Chrome 탭에 연결하지 못했습니다."));
                return;
            }
            send("Page.enable");
            const QJsonArray patterns{
                QJsonObject{{"resourceType", "Document"}, {"requestStage", "Request"}},
                QJsonObject{{"resourceType", "Document"}, {"requestStage", "Response"}}
            };
            send("Fetch.enable", {{"patterns", patterns}}, [this](const QJsonObject &) { checkFrame(); });
        });
        return;
    }
    m_discovery.start();
}

void ChromeCdpClient::send(const QString &method, const QJsonObject &params, Callback callback)
{
    const int id = ++m_nextId;
    QJsonObject command{{"id", id}, {"method", method}, {"params", params}};
    if (!m_session.isEmpty() && !method.startsWith("Browser.") && !method.startsWith("Target."))
        command.insert("sessionId", m_session);
    m_commands.insert(id, {method, std::move(callback)});
    const auto text = QString::fromUtf8(QJsonDocument(command).toJson(QJsonDocument::Compact));
    if (m_socket.sendTextMessage(text) <= 0)
        fail(QStringLiteral("CDP 명령 전송 실패: %1").arg(method));
}

void ChromeCdpClient::message(const QString &text)
{
    if (m_state == State::Idle)
        return;
    const auto object = QJsonDocument::fromJson(text.toUtf8()).object();
    if (object.isEmpty())
    {
        fail(QStringLiteral("Chrome CDP 응답 형식이 올바르지 않습니다."));
        return;
    }
    if (object.contains("id"))
    {
        const auto command = m_commands.take(object.value("id").toInt());
        if (command.method.isEmpty())
            return; // A late response to an already cancelled navigation.
        if (object.contains("error"))
        {
            const QString reason = QStringLiteral("CDP 명령 실패: %1 (코드 %2)").arg(command.method)
                                       .arg(object.value("error").toObject().value("code").toInt());
            if (m_state == State::Receiving && (command.method == "IO.read"
                || command.method == "Fetch.takeResponseBodyAsStream" || command.method == "Page.navigate"))
                endRequest(0, reason);
            else
                fail(reason);
            return;
        }
        if (command.callback)
            command.callback(object.value("result").toObject());
        return;
    }
    const auto method = object.value("method").toString();
    const auto params = object.value("params").toObject();
    if (method == "Target.detachedFromTarget" && params.value("sessionId") == m_session)
    {
        fail(QStringLiteral("OneJAV Chrome 탭이 닫혔습니다."));
        return;
    }
    if (m_session.isEmpty() || object.value("sessionId") != m_session)
        return;
    if (method == "Fetch.requestPaused")
        paused(params);
    else if (method == "Page.domContentEventFired" && m_state == State::Rendering)
    {
        m_timeout.stop();
        m_state = State::Waiting;
        emit confirmationRequired();
    }
}

void ChromeCdpClient::confirm()
{
    if (m_state != State::Waiting)
        return;
    m_state = State::Checking;
    m_timeout.start();
    checkFrame();
}

void ChromeCdpClient::checkFrame()
{
    send("Page.getFrameTree", {}, [this](const QJsonObject &tree)
    {
        const auto frame = tree.value("frameTree").toObject().value("frame").toObject();
        if (m_state == State::Connecting)
        {
            m_frame = frame.value("id").toString();
            if (m_frame.isEmpty() || frame.value("url") != "about:blank")
            {
                fail(QStringLiteral("Chrome 시작 탭을 확인하지 못했습니다."));
                return;
            }
            m_state = State::Opening;
            navigate(m_home);
            return;
        }
        const QUrl url(frame.value("url").toString(), QUrl::StrictMode);
        if (frame.value("id") != m_frame || !OneJav::sameOrigin(m_home, url)
            || !frame.value("unreachableUrl").toString().isEmpty())
        {
            fail(QStringLiteral("Chrome에서 OneJAV 접속을 확인할 수 없습니다."));
            return;
        }
        m_timeout.stop();
        m_state = State::Ready;
        emit ready();
    });
}

void ChromeCdpClient::get(const QUrl &url)
{
    if (!isReady() || !OneJav::sameOrigin(m_home, url))
    {
        fail(QStringLiteral("허용되지 않은 Chrome 요청입니다."));
        return;
    }
    m_state = State::Receiving;
    navigate(url);
}

void ChromeCdpClient::navigate(const QUrl &url)
{
    m_url = url;
    m_redirects = 0;
    m_expectedBytes = -1;
    m_timeout.start();
    send("Page.navigate", {{"url", url.toString(QUrl::FullyEncoded)}}, [this](const QJsonObject &result)
    {
        const QString error = result.value("errorText").toString();
        if (!error.isEmpty() && m_paused.isEmpty())
            endRequest(0, QStringLiteral("Chrome 연결 실패: %1").arg(error));
    });
}

void ChromeCdpClient::paused(const QJsonObject &params)
{
    const QString id = params.value("requestId").toString();
    const QJsonObject requestId{{"requestId", id}};
    if (params.value("frameId") != m_frame)
    {
        send("Fetch.continueRequest", requestId);
        return;
    }
    const auto request = params.value("request").toObject();
    const QUrl url(request.value("url").toString(), QUrl::StrictMode);
    if ((m_state != State::Opening && m_state != State::Receiving) || !m_paused.isEmpty()
        || !OneJav::sameOrigin(m_home, url) || request.value("method") != "GET"
        || url.path() != m_url.path() || url.query() != m_url.query())
    {
        send("Fetch.failRequest", {{"requestId", id}, {"errorReason", "Aborted"}});
        fail(QStringLiteral("Chrome 탭이 요청한 주소와 다른 페이지로 이동했습니다."));
        return;
    }
    m_timeout.start();
    if (!params.contains("responseStatusCode") && !params.contains("responseErrorReason"))
    {
        send("Fetch.continueRequest", requestId);
        return;
    }
    m_paused = id;
    const int status = params.value("responseStatusCode").toInt();
    if (params.contains("responseErrorReason"))
    {
        endRequest(status, QStringLiteral("Chrome 요청 실패: %1").arg(params.value("responseErrorReason").toString()));
        return;
    }
    const auto headers = params.value("responseHeaders").toArray();
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
    {
        const QString location = headerValue(headers, "Location");
        const QUrl next = url.resolved(QUrl(location, QUrl::StrictMode)).adjusted(QUrl::RemoveFragment);
        if (location.isEmpty() || !OneJav::sameOrigin(m_home, next) || ++m_redirects > OneJav::maxRedirects)
        {
            endRequest(status, QStringLiteral("허용되지 않은 리디렉션 또는 횟수 초과"));
            return;
        }
        m_url = next;
        m_paused.clear();
        send("Fetch.continueRequest", requestId);
        return;
    }
    if (status != 200)
    {
        endRequest(status);
        return;
    }
    if (m_state == State::Opening)
    {
        m_state = State::Rendering;
        m_paused.clear();
        send("Fetch.continueRequest", requestId);
        return;
    }
    // CDP can report EOF on a truncated response. Encoded lengths describe the wire, not the decoded stream.
    const QString encoding = headerValue(headers, "Content-Encoding");
    const QString length = headerValue(headers, "Content-Length");
    if (!length.isEmpty() && (encoding.isEmpty() || encoding.compare("identity", Qt::CaseInsensitive) == 0))
    {
        bool valid = false;
        m_expectedBytes = length.toLongLong(&valid);
        if (!valid || m_expectedBytes < 0 || m_expectedBytes > OneJav::maxResponseBytes)
        {
            endRequest(0, m_expectedBytes > OneJav::maxResponseBytes
                ? QStringLiteral("응답 크기 제한(8 MiB) 초과") : QStringLiteral("잘못된 응답 길이"));
            return;
        }
    }
    send("Fetch.takeResponseBodyAsStream", requestId, [this](const QJsonObject &result)
    {
        m_stream = result.value("stream").toString();
        if (m_stream.isEmpty())
            endRequest(0, QStringLiteral("Chrome 응답 스트림을 열 수 없습니다."));
        else
            readChunk();
    });
}

void ChromeCdpClient::readChunk()
{
    send("IO.read", {{"handle", m_stream}, {"size", 64 * 1024}}, [this](const QJsonObject &result)
    {
        if (!result.value("data").isString() || !result.value("eof").isBool())
        {
            endRequest(0, QStringLiteral("Chrome 응답 스트림 형식 오류"));
            return;
        }
        QByteArray chunk = result.value("data").toString().toUtf8();
        if (result.value("base64Encoded").toBool())
        {
            auto decoded = QByteArray::fromBase64Encoding(std::move(chunk), QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded)
            {
                endRequest(0, QStringLiteral("Chrome 바이너리 응답 변환 실패"));
                return;
            }
            chunk = std::move(decoded.decoded);
        }
        if (chunk.size() > OneJav::maxResponseBytes - m_body.size())
        {
            endRequest(0, QStringLiteral("응답 크기 제한(8 MiB) 초과"));
            return;
        }
        if (!chunk.isEmpty())
            m_timeout.start();
        m_body.append(chunk);
        if (!result.value("eof").toBool())
            readChunk();
        else if (m_expectedBytes >= 0 && m_body.size() != m_expectedBytes)
            endRequest(0, QStringLiteral("Chrome 응답 길이가 일치하지 않습니다."));
        else
            endRequest(200);
    });
}

void ChromeCdpClient::endRequest(int status, const QString &error)
{
    if (m_state != State::Receiving)
    {
        fail(QStringLiteral("Chrome 첫 화면 접속 실패: %1")
                 .arg(error.isEmpty() ? QStringLiteral("HTTP %1").arg(status) : error));
        return;
    }
    m_timeout.stop();
    m_commands.clear();
    m_state = State::Ready;
    if (m_paused.isEmpty())
        send("Page.stopLoading");
    releaseResponse();
    QByteArray body;
    if (status == 200 && error.isEmpty())
        body.swap(m_body);
    else
        m_body.clear();
    if (isReady())
        emit response(m_url, status, body, error);
}

void ChromeCdpClient::releaseResponse()
{
    // Taking the stream consumes the response. Cancel the navigation so Chrome never saves a second file.
    if (!m_stream.isEmpty())
        send("IO.close", {{"handle", std::exchange(m_stream, {})}});
    if (!m_paused.isEmpty())
        send("Fetch.failRequest", {{"requestId", std::exchange(m_paused, {})}, {"errorReason", "Aborted"}});
}

void ChromeCdpClient::fail(const QString &reason)
{
    if (m_state == State::Idle)
        return;
    stop();
    emit failed(reason);
}

void ChromeCdpClient::stop()
{
    if (!m_browser)
        return;
    m_state = State::Idle;
    m_discovery.stop();
    m_timeout.stop();
    auto *browser = std::exchange(m_browser, nullptr);
    disconnect(browser, nullptr, this, nullptr);
    if (m_socket.isValid())
    {
        releaseResponse();
        send("Browser.close");
        m_socket.flush();
    }
    else if (browser->state() != QProcess::NotRunning)
        browser->terminate();
    m_socket.abort();
    m_commands.clear();
    m_session.clear();
    m_frame.clear();
    m_paused.clear();
    m_stream.clear();
    m_body.clear();
    if (browser->state() == QProcess::NotRunning)
        browser->deleteLater();
    else
    {
        connect(browser, &QProcess::finished, browser, &QObject::deleteLater);
        QTimer::singleShot(2000, browser, [browser]() { browser->kill(); });
    }
}
