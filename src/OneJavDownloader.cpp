#include "OneJavDownloader.h"

#ifdef Q_OS_WIN
#include "ChromeDnsClient.h"
#endif

#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QUrlQuery>
#include <charconv>
#include <string_view>

namespace
{
constexpr int requestIntervalMs = 2000;
constexpr int maxResponseBytes = 8 * 1024 * 1024;
constexpr int maxSearchPages = 10;

bool readString(std::string_view &data, std::string_view &value)
{
    size_t length = 0;
    const char *end = data.data() + data.size();
    const auto result = std::from_chars(data.data(), end, length);
    if (result.ec != std::errc() || result.ptr == end || *result.ptr != ':')
        return false;
    data.remove_prefix(result.ptr - data.data() + 1);
    if (length > data.size())
        return false;
    value = data.substr(0, length);
    data.remove_prefix(length);
    return true;
}

// Walk bencode by byte length: binary piece hashes can contain arbitrary delimiters.
bool readValue(std::string_view &data, int depth, bool info = false)
{
    if (data.empty() || depth > 64)
        return false;
    const char type = data.front();
    if (type == 'i')
    {
        qint64 number = 0;
        const char *end = data.data() + data.size();
        const auto result = std::from_chars(data.data() + 1, end, number);
        if (result.ec != std::errc() || result.ptr == end || *result.ptr != 'e')
            return false;
        data.remove_prefix(result.ptr - data.data() + 1);
        return true;
    }
    if (type != 'd' && type != 'l')
    {
        std::string_view value;
        return readString(data, value);
    }

    data.remove_prefix(1);
    bool hasInfo = false;
    bool hasName = false;
    bool hasPieceLength = false;
    bool hasPieces = false;
    while (!data.empty() && data.front() != 'e')
    {
        std::string_view key;
        if (type == 'd' && (!readString(data, key) || data.empty()))
            return false;
        const bool infoKey = depth == 0 && key == "info";
        if (infoKey)
        {
            if (hasInfo || data.front() != 'd')
                return false;
            hasInfo = true;
        }
        if (info)
        {
            const bool stringValue = data.front() >= '0' && data.front() <= '9';
            if (key == "name")
                hasName = stringValue;
            if (key == "piece length")
                hasPieceLength = data.front() == 'i';
            if ((key == "pieces" && stringValue) || (key == "file tree" && data.front() == 'd'))
                hasPieces = true;
        }
        if (!readValue(data, depth + 1, infoKey))
            return false;
    }
    if (data.empty())
        return false;
    data.remove_prefix(1);
    return (depth != 0 || hasInfo) && (!info || (hasName && hasPieceLength && hasPieces));
}
}

OneJavDownloader::OneJavDownloader(QNetworkAccessManager &network, QObject *parent, const QUrl &site)
    : QObject(parent)
    , m_network(network)
    , m_site(site)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &OneJavDownloader::request);
}

bool OneJavDownloader::start(const QVector<VideoResult> &results, const QString &directory,
                             QString &error, const QString &chromeShortcut)
{
    error.clear();
    if (busy())
    {
        error = QStringLiteral("OneJAV 다운로드가 이미 진행 중입니다.");
        return false;
    }
    static const QRegularExpression code(QStringLiteral("\\A([0-9]{7,8})_?\\z"));
    QStringList numbers;
    for (const auto &result : results)
    {
        for (const auto &candidate : result.candidates)
        {
            const auto match = code.match(candidate.code);
            if (!match.hasMatch())
            {
                error = QStringLiteral("품번 후보의 형식이 잘못되었습니다.");
                return false;
            }
            numbers.append(match.captured(1));
        }
    }
    numbers.removeDuplicates();
    if (numbers.isEmpty())
    {
        error = QStringLiteral("검색할 품번 후보가 없습니다.");
        return false;
    }
    if (!QDir::isAbsolutePath(directory) || !QDir().mkpath(directory))
    {
        error = QStringLiteral("다운로드 폴더를 사용할 수 없습니다: %1").arg(directory);
        return false;
    }
    if (!chromeShortcut.isEmpty())
    {
#ifdef Q_OS_WIN
        auto *chrome = new ChromeDnsClient(this);
        if (!chrome->configure(chromeShortcut, error))
        {
            delete chrome;
            return false;
        }
        m_chrome = chrome;
        connect(chrome, &ChromeDnsClient::ready, this, [this]()
        {
            m_waitingForChrome = true;
            emit chromeConfirmationRequired();
        });
        connect(chrome, &ChromeDnsClient::received, this, &OneJavDownloader::receive);
        connect(chrome, &ChromeDnsClient::failed, this, [this](const QString &message)
        {
            complete(Outcome::Failed, message);
            if (busy())
                cancel();
        });
#else
        error = QStringLiteral("Chrome 보안 DNS 바로가기는 Windows에서만 사용할 수 있습니다.");
        return false;
#endif
    }
    m_directory = QDir(directory);
    m_pending = numbers;
    m_details.clear();
    m_saved = m_failed = 0;
    nextNumber();
    return true;
}

#ifdef Q_OS_WIN
void OneJavDownloader::confirmChrome()
{
    if (m_waitingForChrome)
    {
        m_waitingForChrome = false;
        m_timer.start(0);
    }
}
#endif

void OneJavDownloader::nextNumber()
{
    m_matches.clear();
    m_download.clear();
    m_page = 1;
    m_timer.start(0);
}

QString OneJavDownloader::filePath() const
{
    return m_directory.filePath(m_pending.first() + QStringLiteral(".torrent"));
}

void OneJavDownloader::request()
{
    if (QFileInfo::exists(filePath()))
    {
        complete(Outcome::Skipped, QStringLiteral("이미 파일이 있어 건너뜀"));
        return;
    }
    const qint64 wait = m_lastRequest.isValid() ? requestIntervalMs - m_lastRequest.elapsed() : 0;
    if (wait > 0)
    {
        m_timer.start(int(wait));
        return;
    }

#ifdef Q_OS_WIN
    if (m_chrome && !m_chrome->isReady())
    {
        emit progress(m_details.size(), m_details.size() + m_pending.size(),
                      QStringLiteral("OneJAV: Chrome 보안 DNS 창 여는 중"));
        if (!busy())
            return;
        m_lastRequest.start();
        m_chrome->open(m_site);
        return;
    }
#endif

    QUrl url = m_download;
    if (url.isEmpty())
    {
        url = m_site;
        url.setPath(QStringLiteral("/search/") + m_pending.first());
        if (m_page > 1)
            url.setQuery(QStringLiteral("page=%1").arg(m_page));
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(20000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);
    m_lastRequest.start();
#ifdef Q_OS_WIN
    if (m_chrome)
        m_chrome->get(request, maxResponseBytes);
    else
#endif
        requestWithQt(request);
    if (busy())
        emit progress(m_details.size(), m_details.size() + m_pending.size(),
                      QStringLiteral("OneJAV: %1 · %2").arg(m_pending.first(),
                          m_download.isEmpty() ? QStringLiteral("검색 중 (%1페이지)").arg(m_page)
                                               : QStringLiteral(".torrent 다운로드 중")));
}

void OneJavDownloader::requestWithQt(const QNetworkRequest &request)
{
    m_reply = m_network.get(request);
    m_reply->setReadBufferSize(maxResponseBytes + 1);
    connect(m_reply, &QNetworkReply::readyRead, this, [this]()
    {
        if (m_reply->bytesAvailable() > maxResponseBytes)
        {
            abortRequest();
            complete(Outcome::Failed, QStringLiteral("응답 크기 제한(8 MiB) 초과"));
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, [this]()
    {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error;
        if (reply->error() != QNetworkReply::NoError || status != 200)
            error = status == 0 ? QStringLiteral("OneJAV 연결 실패: %1").arg(reply->errorString())
                                : QStringLiteral("요청 실패 (HTTP %1, 네트워크 코드 %2)")
                                      .arg(status).arg(int(reply->error()));
        receive(reply->url(), status, error.isEmpty() ? reply->readAll() : QByteArray(), error);
    });
}

void OneJavDownloader::receive(const QUrl &url, int status, const QByteArray &body, const QString &error)
{
    if (status != 200 || !error.isEmpty())
    {
        QString message = error;
        if (status == 429)
            message = QStringLiteral("요청 한도 초과 (HTTP 429)");
        else if (status == 403)
            message = QStringLiteral("OneJAV 접근 거부 (HTTP 403)");
        else if (message.isEmpty())
            message = QStringLiteral("요청 실패 (HTTP %1)").arg(status);
        complete(Outcome::Failed, message);
        if ((status == 403 || status == 429) && busy())
            cancel();
        return;
    }
    if (m_download.isEmpty())
        readSearchPage(url, body);
    else
        saveTorrent(body);
}

void OneJavDownloader::readSearchPage(const QUrl &pageUrl, const QByteArray &body)
{
    static const QRegularExpression anchor(
        QStringLiteral(R"(<a\b[^>]*?\shref\s*=\s*(["'])([^"'<>]+)\1)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression downloadPath(
        QStringLiteral(R"(^/torrent/([^/]+)/download/[0-9]+/[^/]+\.torrent$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression number(QStringLiteral("(?<![0-9])([0-9]{7,8})(?![0-9])"));

    const QString html = QString::fromUtf8(body);
    auto links = anchor.globalMatch(html);
    if (!links.hasNext())
    {
        complete(Outcome::Failed, QStringLiteral("검색 페이지 형식 또는 사이트 접근 제한 확인 필요"));
        return;
    }
    bool hasNext = false;
    while (links.hasNext())
    {
        const QString href = links.next().captured(2).replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        QUrl url = pageUrl.resolved(QUrl(href, QUrl::StrictMode));
        url.setFragment({});
        if (!url.isValid() || url.scheme() != m_site.scheme() || url.host() != m_site.host()
            || url.port(443) != m_site.port(443) || !url.userInfo().isEmpty())
            continue;
        if (url.path() == pageUrl.path()
            && QUrlQuery(url).queryItemValue("page") == QString::number(m_page + 1))
            hasNext = true;

        // Only the product slug identifies the result, not the download ID or filename.
        const auto match = downloadPath.match(url.path());
        if (!match.hasMatch())
            continue;
        QString slug = match.captured(1);
        if (slug.startsWith("fc2", Qt::CaseInsensitive))
            slug.remove(0, 3);
        if (number.match(slug).captured(1) == m_pending.first() && !m_matches.contains(url))
            m_matches.append(url);
    }
    if (hasNext)
    {
        if (m_page == maxSearchPages)
        {
            complete(Outcome::Failed, QStringLiteral("검색 범위를 초과해 전체 결과를 확인하지 못함"));
            return;
        }
        ++m_page;
        m_timer.start(0);
    }
    else if (m_matches.isEmpty())
        complete(Outcome::Skipped, QStringLiteral("품번이 일치하는 다운로드 링크 없음"));
    else if (m_matches.size() == 1)
        choose(0);
    else
    {
        QStringList choices;
        for (int i = 0; i < m_matches.size(); ++i)
            choices << QStringLiteral("[%1] %2").arg(i + 1).arg(m_matches.at(i).path());
        emit selectionRequired(m_pending.first(), choices);
    }
}

void OneJavDownloader::choose(int index)
{
    if (!busy())
        return;
    if (index < 0)
    {
        complete(Outcome::Skipped, QStringLiteral("사용자가 선택을 건너뜀"));
        return;
    }
    if (index >= m_matches.size())
    {
        complete(Outcome::Failed, QStringLiteral("선택한 검색 결과가 유효하지 않음"));
        return;
    }
    m_download = m_matches.at(index);
    m_timer.start(0);
}

void OneJavDownloader::saveTorrent(const QByteArray &body)
{
    std::string_view data(body.constData(), body.size());
    if (!body.startsWith('d') || !readValue(data, 0) || !data.empty())
    {
        complete(Outcome::Failed, QStringLiteral("유효한 .torrent 응답이 아님"));
        return;
    }
    // Publish a complete file without overwriting a file created during the transfer.
    QTemporaryFile file(m_directory.filePath(QStringLiteral(".onejav-XXXXXX")));
    if (!file.open() || file.write(body) != body.size() || !file.flush() || !file.rename(filePath()))
    {
        complete(Outcome::Failed, QStringLiteral("저장 실패: %1").arg(file.errorString()));
        return;
    }
    file.setAutoRemove(false);
    complete(Outcome::Saved, QStringLiteral("저장 완료: %1").arg(QDir::toNativeSeparators(filePath())));
}

void OneJavDownloader::complete(Outcome outcome, const QString &message)
{
    if (outcome == Outcome::Saved)
        ++m_saved;
    else if (outcome == Outcome::Failed)
        ++m_failed;
    m_details << QStringLiteral("%1: %2").arg(m_pending.takeFirst(), message);
    const bool last = m_pending.isEmpty();
    if (!last)
        nextNumber();
    emit progress(m_details.size(), m_details.size() + m_pending.size(), m_details.last());
    if (last)
        finish(false);
}

void OneJavDownloader::abortRequest()
{
    if (!m_reply)
        return;
    disconnect(m_reply, nullptr, this, nullptr);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}

void OneJavDownloader::cancel()
{
    if (!busy())
        return;
    m_timer.stop();
    abortRequest();
    finish(true);
}

void OneJavDownloader::finish(bool cancelled)
{
#ifdef Q_OS_WIN
    if (m_chrome)
    {
        m_waitingForChrome = false;
        m_chrome->disconnect(this);
        m_chrome->stop();
        m_chrome->deleteLater();
        m_chrome = nullptr;
    }
#endif
    m_pending.clear();
    emit finished(m_saved, m_details.size() - m_saved - m_failed, m_failed, cancelled, m_details);
}
