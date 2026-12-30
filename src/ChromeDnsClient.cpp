#include "ChromeDnsClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <qt_windows.h>
#include <string>

namespace
{
QUrl redirectUrl(const QUrl &url, const QJsonArray &headers)
{
    for (const auto &entry : headers)
    {
        const auto header = entry.toObject();
        if (header["name"].toString().compare("location", Qt::CaseInsensitive) != 0)
            continue;
        const QUrl location(header["value"].toString(), QUrl::StrictMode);
        const QUrl next = url.resolved(location).adjusted(QUrl::RemoveFragment);
        if (location.isValid() && next.isValid() && next.scheme() == url.scheme()
            && next.host() == url.host() && next.port(443) == url.port(443) && next.userInfo().isEmpty())
            return next;
        break;
    }
    return {};
}
}

QString ChromeDnsClient::findExecutable()
{
    // Only use standard Chrome installations, not the working directory or PATH.
    for (const char *name : {"ProgramW6432", "ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"})
    {
        const QDir root(qEnvironmentVariable(name));
        if (!root.isAbsolute())
            continue;
        const QFileInfo chrome(root, QStringLiteral("Google/Chrome/Application/chrome.exe"));
        if (chrome.isFile())
            return chrome.absoluteFilePath();
    }
    return {};
}

ChromeDnsClient::ChromeDnsClient(QObject *parent)
    : QObject(parent)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this]()
    {
        fail(QStringLiteral("Chrome 보안 DNS 요청 시간 초과"));
    });
    connect(&m_process, &QProcess::started, this, [this]()
    {
        // Leave the visible home page to the user. Only attach to our own blank tab.
        send("Target.createTarget", {{"url", "about:blank"}, {"background", true}, {"hidden", true}});
    });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &ChromeDnsClient::readMessages);
    connect(&m_process, &QProcess::errorOccurred, this, [this]()
    {
        fail(QStringLiteral("Chrome 실행 또는 통신 실패: %1").arg(m_process.errorString()));
    });
    connect(&m_process, &QProcess::finished, this, [this]()
    {
        fail(QStringLiteral("Chrome이 종료되었습니다. Chrome 버전과 실행 정책을 확인하세요."));
    });
}

ChromeDnsClient::~ChromeDnsClient()
{
    stop();
    if (m_process.state() != QProcess::NotRunning && !m_process.waitForFinished(1500))
    {
        m_process.kill();
        m_process.waitForFinished(1000);
    }
}

bool ChromeDnsClient::configure(QString &error)
{
    const QString program = findExecutable();
    if (program.isEmpty())
    {
        error = QStringLiteral("Google Chrome을 찾지 못했습니다. 이 PC의 Chrome 설치 경로를 확인하세요.");
        return false;
    }

    const QJsonObject settings{{"mode", "secure"}, {"templates", "https://cloudflare-dns.com/dns-query"}};
    const QByteArray json = QJsonDocument(QJsonObject{{"dns_over_https", settings}}).toJson();
    QFile isolated(m_profile.filePath("Local State"));
    if (!m_profile.isValid() || !isolated.open(QIODevice::WriteOnly | QIODevice::NewOnly)
        || isolated.write(json) != json.size() || !isolated.flush())
    {
        error = QStringLiteral("Chrome 보안 DNS 임시 프로필을 만들 수 없습니다.");
        return false;
    }

    m_process.setProgram(program);
    m_process.setWorkingDirectory(QFileInfo(program).absolutePath());
    m_process.setArguments({"--new-window", "--no-first-run", "--no-default-browser-check",
                            "--disable-background-networking", "--remote-debugging-pipe",
                            "--user-data-dir=" + QDir::toNativeSeparators(m_profile.path())});
    m_process.setStandardErrorFile(QProcess::nullDevice());
    // Chrome on Windows takes the inherited pipe handles by number. No listening port is needed.
    m_process.setCreateProcessArgumentsModifier(
        [command = std::wstring()](QProcess::CreateProcessArguments *args) mutable
    {
        command = args->arguments;
        command += L" --remote-debugging-io-pipes=";
        command += std::to_wstring(reinterpret_cast<quintptr>(args->startupInfo->hStdInput));
        command += L",";
        command += std::to_wstring(reinterpret_cast<quintptr>(args->startupInfo->hStdOutput));
        args->arguments = command.data();
    });
    return true;
}

void ChromeDnsClient::open(const QUrl &home)
{
    m_timeout.start(20000);
    QStringList arguments = m_process.arguments();
    arguments << home.toString(QUrl::FullyEncoded);
    m_process.start(m_process.program(), arguments);
}

void ChromeDnsClient::get(const QNetworkRequest &request, int maxBytes)
{
    m_url = request.url();
    m_maxBytes = maxBytes;
    m_redirectsLeft = request.maximumRedirectsAllowed();
    m_body.clear();
    m_timeout.start(request.transferTimeout());
    send("Page.navigate", {{"url", m_url.toString(QUrl::FullyEncoded)}});
}

void ChromeDnsClient::stop()
{
    m_timeout.stop();
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning)
        m_process.closeWriteChannel();
}

void ChromeDnsClient::fail(const QString &error)
{
    stop();
    emit failed(error);
}

void ChromeDnsClient::send(const QString &method, const QJsonObject &params)
{
    m_method = method;
    QJsonObject command{{"id", ++m_id}, {"method", method}, {"params", params}};
    if (!m_session.isEmpty())
        command["sessionId"] = m_session;
    const auto data = QJsonDocument(command).toJson(QJsonDocument::Compact) + '\0';
    if (m_process.write(data) != data.size())
        fail(QStringLiteral("Chrome에 요청을 전달하지 못했습니다."));
}

void ChromeDnsClient::readMessages()
{
    m_buffer += m_process.readAllStandardOutput();
    qsizetype end;
    while ((end = m_buffer.indexOf('\0')) >= 0)
    {
        const auto message = QJsonDocument::fromJson(m_buffer.left(end));
        m_buffer.remove(0, end + 1);
        if (!m_timeout.isActive())
            continue;
        if (!message.isObject())
        {
            fail(QStringLiteral("Chrome 응답을 읽을 수 없습니다."));
            return;
        }
        handleMessage(message.object());
    }
}

void ChromeDnsClient::handleMessage(const QJsonObject &message)
{
    if (message["method"] == "Fetch.requestPaused" && message["sessionId"] == m_session)
    {
        readResponse(message["params"].toObject());
        return;
    }
    // A paused navigation can report its cancellation after the next command.
    if (message["id"].toInt() != m_id)
        return;
    if (message.contains("error"))
    {
        fail(QStringLiteral("Chrome 통신 오류: %1 (%2)").arg(m_method)
                 .arg(message["error"].toObject()["code"].toInt()));
        return;
    }
    const auto result = message["result"].toObject();
    if (m_method == "Target.createTarget")
        send("Target.attachToTarget", {{"targetId", result["targetId"]}, {"flatten", true}});
    else if (m_method == "Target.attachToTarget")
    {
        m_session = result["sessionId"].toString();
        const QJsonObject pattern{{"resourceType", "Document"}, {"requestStage", "Response"}};
        send("Fetch.enable", {{"patterns", QJsonArray{pattern}}});
    }
    else if (m_method == "Fetch.enable")
    {
        m_timeout.stop();
        emit ready();
    }
    else if (m_method == "Page.navigate" && result.contains("errorText"))
        finish(0, QStringLiteral("Chrome 연결 실패: %1").arg(result["errorText"].toString()));
    else if (m_method == "Fetch.takeResponseBodyAsStream")
    {
        m_stream = result["stream"].toString();
        readChunk();
    }
    else if (m_method == "IO.read")
    {
        const auto data = result["data"].toString().toUtf8();
        if (result["base64Encoded"].toBool())
        {
            const auto decoded = QByteArray::fromBase64Encoding(data, QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded)
                return fail(QStringLiteral("Chrome 바이너리 응답을 해석할 수 없습니다."));
            m_body += decoded.decoded;
        }
        else
            m_body += data;
        if (m_body.size() > m_maxBytes)
            finish(0, QStringLiteral("응답 크기 제한 초과"));
        else if (result["eof"].toBool())
            finish(200);
        else
            readChunk();
    }
}

void ChromeDnsClient::readResponse(const QJsonObject &params)
{
    m_requestId = params["requestId"].toString();
    const int status = params["responseStatusCode"].toInt();
    if (status == 200)
        send("Fetch.takeResponseBodyAsStream", {{"requestId", m_requestId}});
    else if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
    {
        const QUrl next = redirectUrl(m_url, params["responseHeaders"].toArray());
        if (next.isEmpty() || m_redirectsLeft-- <= 0)
            return finish(0, QStringLiteral("허용되지 않은 리디렉션 또는 횟수 초과"));
        m_url = next;
        send("Fetch.failRequest", {{"requestId", m_requestId}, {"errorReason", "Aborted"}});
        m_requestId.clear();
        send("Page.navigate", {{"url", m_url.toString(QUrl::FullyEncoded)}});
    }
    else if (status == 0)
        finish(0, QStringLiteral("Chrome 연결 실패: %1").arg(params["responseErrorReason"].toString()));
    else
        finish(status);
}

void ChromeDnsClient::readChunk()
{
    send("IO.read", {{"handle", m_stream}, {"size", qMin(65536, m_maxBytes + 1 - int(m_body.size()))}});
}

void ChromeDnsClient::finish(int status, const QString &error)
{
    // Consume bytes without letting Chrome render the page or launch a download.
    if (!m_stream.isEmpty())
        send("IO.close", {{"handle", m_stream}});
    if (!m_requestId.isEmpty())
        send("Fetch.failRequest", {{"requestId", m_requestId}, {"errorReason", "Aborted"}});
    m_stream.clear();
    m_requestId.clear();
    if (!m_timeout.isActive())
        return;
    m_timeout.stop();
    if (status != 200)
        m_body.clear();
    emit received(m_url, status, m_body, error);
}
