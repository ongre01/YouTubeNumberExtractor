#include "OneJavDownloader.h"

#include "ChromeWindow.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryFile>
#include <QUrlQuery>
#include <charconv>
#include <string_view>
#include <utility>

namespace
{
constexpr int requestIntervalMs = 2000;
constexpr int maxResponseBytes = 8 * 1024 * 1024;
constexpr int maxSearchPages = 10;
constexpr int downloadPollMs = 500;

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
bool readValue(std::string_view &data, int depth, bool info = false, std::string_view *name = nullptr)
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
            {
                hasName = stringValue;
                std::string_view rest = data;
                if (stringValue && name)
                    readString(rest, *name);
            }
            if (key == "piece length")
                hasPieceLength = data.front() == 'i';
            if ((key == "pieces" && stringValue) || (key == "file tree" && data.front() == 'd'))
                hasPieces = true;
        }
        if (!readValue(data, depth + 1, infoKey, name))
            return false;
    }
    if (data.empty())
        return false;
    data.remove_prefix(1);
    return (depth != 0 || hasInfo) && (!info || (hasName && hasPieceLength && hasPieces));
}

// A complete .torrent: one bencoded dictionary with a usable "info" entry.
bool isTorrent(const QByteArray &body, QString *title = nullptr)
{
    std::string_view data(body.constData(), body.size());
    std::string_view name;
    if (!body.startsWith('d') || !readValue(data, 0, false, &name) || !data.empty())
        return false;
    if (title)
        *title = QString::fromUtf8(name.data(), qsizetype(name.size()));
    return true;
}

QString failureName(Failure failure)
{
    switch (failure)
    {
    case Failure::Connection: return QStringLiteral("연결 실패");
    case Failure::Challenge: return QStringLiteral("접속 확인 반복");
    case Failure::Blocked: return QStringLiteral("사이트 차단");
    case Failure::RateLimit: return QStringLiteral("요청 제한");
    case Failure::PageFormat: return QStringLiteral("페이지 형식 변경");
    case Failure::SearchRange: return QStringLiteral("검색 범위 초과");
    case Failure::Download: return QStringLiteral("다운로드 실패");
    case Failure::Save: return QStringLiteral("저장 실패");
    case Failure::Engine: return QStringLiteral("엔진 오류");
    case Failure::None: break;
    }
    return QStringLiteral("기타");
}

// The 7-8 digit numbers in a text, such as a file name.
QStringList numbersIn(const QString &text)
{
    static const QRegularExpression number(QStringLiteral("(?<![0-9])([0-9]{7,8})(?![0-9])"));
    QStringList numbers;
    auto matches = number.globalMatch(text);
    while (matches.hasNext())
        numbers << matches.next().captured(1);
    numbers.removeDuplicates();
    return numbers;
}

// The name Chrome saved a download under, without the " (1)" it adds when its own
// folder already has a file of that name.
QString withoutCopyMark(QString name)
{
    static const QRegularExpression mark(QStringLiteral(R"( \([0-9]{1,3}\)(?=(?:\.[^.]*)?\z))"));
    return name.remove(mark);
}

// Where a download of that name goes: always inside the folder, always a .torrent,
// and numbered _(2), _(3)... when the folder already has the name.
QString freePath(const QDir &directory, QString name)
{
    // Separators and the other characters Windows does not allow in a file name.
    static const QRegularExpression unsafe(QStringLiteral(R"([\x00-\x1F<>:"/\\|?*])"));
    name.replace(unsafe, QStringLiteral("_"));
    if (!name.endsWith(QStringLiteral(".torrent"), Qt::CaseInsensitive))
        name += QStringLiteral(".torrent");
    const QFileInfo parts(name);
    QString path = directory.filePath(name);
    for (int copy = 2; QFileInfo::exists(path); ++copy)
    {
        path = directory.filePath(QStringLiteral("%1_(%2).%3")
                                      .arg(parts.completeBaseName(), QString::number(copy), parts.suffix()));
    }
    return path;
}
}

OneJavDownloader::OneJavDownloader(QNetworkAccessManager &network, QObject *parent, const QUrl &site)
    : QObject(parent)
    , m_network(network)
    , m_site(site)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &OneJavDownloader::request);
    m_poll.setInterval(downloadPollMs);
    connect(&m_poll, &QTimer::timeout, this, &OneJavDownloader::checkDownloads);
}

bool OneJavDownloader::start(const QVector<VideoResult> &results, const QString &directory,
                             QString &error, ChromeWindow *chrome, PageLoader *loader)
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
    m_directory = QDir(directory);
    m_pending = numbers;
    m_details.clear();
    m_numbers.clear();
    m_saved = m_failed = 0;
    m_failures.clear();
    m_stopReason.clear();
    m_loader = loader;
    m_chrome = loader ? nullptr : chrome;
    if (m_loader)
    {
        connect(m_loader, &PageLoader::finished, this, &OneJavDownloader::takeResult);
        connect(m_loader, &PageLoader::logLine, this, &OneJavDownloader::log);
        connect(m_loader, &PageLoader::skipRequested, this, &OneJavDownloader::skip);
        connect(m_loader, &PageLoader::stopRequested, this, &OneJavDownloader::cancel);
    }
    if (m_chrome)
    {
        connect(m_chrome, &ChromeWindow::closedByUser, this, [this]()
        {
            if (busy())
                notice(QStringLiteral("Chrome 창이 닫혔습니다. '다시 열기'를 누르세요."), false);
        });
    }
    m_log.open(m_logDirectory);
    log(QStringLiteral("작업 시작: 앱 %1, Qt %2, 방식 %3, 품번 %4개, 저장 폴더 %5")
            .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion()),
                 m_loader ? QStringLiteral("내장 브라우저")
                     : m_chrome ? QStringLiteral("Chrome 반자동") : QStringLiteral("Qt 자동"))
            .arg(numbers.size())
            .arg(QDir::toNativeSeparators(directory)));
    nextNumber();
    return true;
}

void OneJavDownloader::nextNumber()
{
    m_posts.clear();
    m_matches.clear();
    m_download.clear();
    m_page = 1;
    m_file = 0;
    m_retries = 0;
    m_savedPaths.clear();
    m_errors.clear();
    m_failure = Failure::None;
    // The window shows the number that its skip button applies to, also while waiting.
    if (m_loader)
        m_loader->setStatus(QStringLiteral("OneJAV %1/%2 · %3: 대기 중")
                                .arg(m_details.size() + 1).arg(m_details.size() + m_pending.size())
                                .arg(m_pending.first()));
    m_timer.start(0);
}

QUrl OneJavDownloader::searchUrl() const
{
    QUrl url = m_site;
    url.setPath(QStringLiteral("/search/") + m_pending.first());
    if (m_page > 1)
        url.setQuery(QStringLiteral("page=%1").arg(m_page));
    return url;
}

void OneJavDownloader::request()
{
    const qint64 wait = m_lastRequest.isValid() ? requestIntervalMs - m_lastRequest.elapsed() : 0;
    if (wait > 0)
    {
        m_timer.start(int(wait));
        return;
    }

    if (m_chrome)
    {
        openSearchPage();
        return;
    }

    const QUrl url = m_download.isEmpty() ? searchUrl() : m_download;
    QString step = m_download.isEmpty() ? QStringLiteral("검색 중 (%1페이지)").arg(m_page)
                                        : QStringLiteral(".torrent 다운로드 중");
    if (!m_download.isEmpty() && m_matches.size() > 1)
        step += QStringLiteral(" (%1/%2)").arg(m_file + 1).arg(m_matches.size());
    const int done = m_details.size();
    const int total = m_details.size() + m_pending.size();
    const QString description = QStringLiteral("OneJAV: %1 · %2").arg(m_pending.first(), step);
    if (m_loader)
    {
        // The loader logs the address itself.
        log(QStringLiteral("[%1] %2").arg(m_pending.first(), step));
        m_loader->setStatus(QStringLiteral("OneJAV %1/%2 · %3: %4")
                                .arg(done + 1).arg(total).arg(m_pending.first(), step));
        m_lastRequest.start();
        if (m_download.isEmpty())
            m_loader->loadPage(url);
        else
            m_loader->loadFile(url);
        emit progress(done, total, description);
        return;
    }
    log(QStringLiteral("[%1] 요청: %2").arg(m_pending.first(), url.toString()));
    QNetworkRequest request(url);
    request.setTransferTimeout(20000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);
    m_lastRequest.start();
    m_reply = m_network.get(request);
    m_reply->setReadBufferSize(maxResponseBytes + 1);
    connect(m_reply, &QNetworkReply::readyRead, this, [this]()
    {
        if (m_reply->bytesAvailable() > maxResponseBytes)
        {
            abortRequest();
            fail(m_download.isEmpty() ? Failure::PageFormat : Failure::Download,
                 QStringLiteral("응답 크기 제한(8 MiB) 초과"), false, true);
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, [this]()
    {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        log(QStringLiteral("[%1] 응답: HTTP %2, %3 bytes").arg(m_pending.first()).arg(status)
                .arg(reply->bytesAvailable()));
        PageResult result;
        result.url = reply->url();
        if (reply->error() != QNetworkReply::NoError || status != 200)
        {
            // A redirect that was not followed means the site no longer answers in place.
            result.failure = status >= 300 && status < 400 ? Failure::PageFormat : failureOfStatus(status);
            result.error = status == 429 ? QStringLiteral("요청 한도 초과 (HTTP 429)")
                : status == 0 ? QStringLiteral("OneJAV 연결 실패: %1").arg(reply->errorString())
                              : QStringLiteral("요청 실패 (HTTP %1, 네트워크 코드 %2)")
                                    .arg(status).arg(int(reply->error()));
            result.stopBatch = status == 429;
        }
        else
            result.body = reply->readAll();
        takeResult(result);
    });
    emit progress(done, total, description);
}

// The answer to one request, from the browser window or from Qt's network.
void OneJavDownloader::takeResult(const PageResult &result)
{
    if (!busy())
        return;
    if (result.failure != Failure::None)
        fail(result.failure, result.error, result.stopBatch, result.permanent);
    else if (m_download.isEmpty())
        readSearchPage(result.url, result.body);
    else
        saveTorrent(result.body, m_download.fileName()); // the name the site's link gives
}

void OneJavDownloader::readSearchPage(const QUrl &pageUrl, const QByteArray &body)
{
    static const QRegularExpression anchor(
        QStringLiteral(R"(<a\b[^>]*?\shref\s*=\s*(["'])([^"'<>]+)\1)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression downloadPath(
        QStringLiteral(R"(^/torrent/([^/]+)/download/[0-9]+/([^/]+\.torrent)$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression number(QStringLiteral("(?<![0-9])([0-9]{7,8})(?![0-9])"));

    const QString html = QString::fromUtf8(body);
    auto links = anchor.globalMatch(html);
    if (!links.hasNext())
    {
        fail(Failure::PageFormat, QStringLiteral("검색 페이지 형식 또는 사이트 접근 제한 확인 필요"));
        return;
    }
    bool hasNext = false;
    QSet<QUrl> downloads; // counted for the log
    while (links.hasNext())
    {
        const QString href = links.next().captured(2).replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        QUrl url = pageUrl.resolved(QUrl(href, QUrl::StrictMode));
        url.setFragment({});
        if (!url.isValid() || url.scheme() != pageUrl.scheme() || url.host() != pageUrl.host()
            || url.port(443) != pageUrl.port(443) || !url.userInfo().isEmpty())
            continue;
        if (url.path() == pageUrl.path()
            && QUrlQuery(url).queryItemValue("page") == QString::number(m_page + 1))
            hasNext = true;

        // Only the product slug identifies the result, not the download ID or filename.
        const auto match = downloadPath.match(url.path());
        if (!match.hasMatch())
            continue;
        downloads.insert(url);
        const QString post = match.captured(1).toLower();
        QString slug = post;
        if (slug.startsWith(QStringLiteral("fc2")))
            slug.remove(0, 3);
        if (number.match(slug).captured(1) != m_pending.first())
            continue;
        // The download ID changes between requests; the post and file names do not.
        const std::pair<QString, QString> key{post, match.captured(2).toLower()};
        if (!m_posts.contains(key))
            m_posts.insert(key, url);
    }
    log(QStringLiteral("[%1] 검색 결과 %2페이지: 다운로드 링크 %3개, 품번 일치 누적 %4개")
            .arg(m_pending.first()).arg(m_page).arg(downloads.size()).arg(m_posts.size()));
    if (hasNext)
    {
        if (m_page == maxSearchPages)
        {
            fail(Failure::SearchRange, QStringLiteral("검색 범위를 초과해 전체 결과를 확인하지 못함"));
            return;
        }
        ++m_page;
        m_retries = 0;
        m_timer.start(0);
    }
    else if (m_posts.isEmpty())
        complete(NumberResult::Status::NoLink, QStringLiteral("품번이 일치하는 다운로드 링크 없음"));
    else
    {
        // Every matching file is fetched, in the order of the post names.
        m_matches = m_posts.values();
        if (m_matches.size() > 1)
        {
            QStringList posts;
            for (const auto &key : m_posts.keys())
                posts << key.first;
            log(QStringLiteral("[%1] 일치하는 파일 %2개를 모두 받음: %3")
                    .arg(m_pending.first()).arg(m_matches.size()).arg(posts.join(QStringLiteral(", "))));
        }
        m_download = m_matches.first();
        m_retries = 0;
        m_timer.start(0);
    }
}

void OneJavDownloader::openSearchPage()
{
    const QString number = m_pending.first();
    const QUrl url = searchUrl();
    log(QStringLiteral("[%1] Chrome에서 검색 페이지 열기: %2").arg(number, url.toString()));
    m_lastRequest.start();
    QString error;
    if (!m_chrome->open(url, error))
    {
        fail(Failure::Engine, error, true);
        return;
    }
    // Only files that appear from now on belong to this number.
    m_ignored = downloadedFiles();
    m_sizes.clear();
    m_poll.start();
    const int index = m_details.size() + 1;
    const int total = m_details.size() + m_pending.size();
    emit manualStep(number, index, total);
    if (m_poll.isActive()) // A slot may have cancelled the batch.
        emit progress(m_details.size(), total,
                      QStringLiteral("OneJAV %1/%2 · %3: Chrome에서 Download를 누르세요.")
                          .arg(index).arg(total).arg(number));
}

QStringList OneJavDownloader::downloadedFiles() const
{
    const QString folder = m_chrome ? m_chrome->downloadDirectory() : QString();
    // An empty path would mean the current directory.
    return folder.isEmpty() ? QStringList() : QDir(folder).entryList(QDir::Files, QDir::Name);
}

void OneJavDownloader::checkDownloads()
{
    const QStringList names = downloadedFiles();
    for (const QString &name : names)
    {
        // Chrome gives a file its final name only when the download is complete.
        if (m_ignored.contains(name) || name.endsWith(QStringLiteral(".crdownload"), Qt::CaseInsensitive)
            || name.endsWith(QStringLiteral(".tmp"), Qt::CaseInsensitive))
            continue;
        const QString path = QDir(m_chrome->downloadDirectory()).filePath(name);
        const qint64 size = QFileInfo(path).size();
        if (size == 0 || m_sizes.value(name, -1) != size)
        {
            m_sizes.insert(name, size);
            continue;
        }
        m_sizes.remove(name);
        takeFile(path);
        return; // takeFile may have moved on to the next number.
    }
}

void OneJavDownloader::takeFile(const QString &path)
{
    const QString number = m_pending.first();
    const QString name = QFileInfo(path).fileName();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        m_ignored << name;
        notice(QStringLiteral("받은 파일을 읽을 수 없습니다(%1): %2").arg(name, file.errorString()), false);
        return;
    }
    const QByteArray body = file.read(maxResponseBytes + 1);
    file.close();
    log(QStringLiteral("[%1] 파일 감지: %2 (%3 bytes)").arg(number, name).arg(QFileInfo(path).size()));

    QString title;
    if (body.size() > maxResponseBytes || !isTorrent(body, &title))
    {
        if (!file.remove())
            m_ignored << name;
        notice(QStringLiteral("받은 파일이 .torrent가 아닙니다(%1). 다시 받아 주세요.").arg(name), false);
        return;
    }
    const QStringList numbers = numbersIn(name + ' ' + title);
    if (!numbers.isEmpty() && !numbers.contains(number))
    {
        m_held = path;
        m_ignored << name;
        notice(QStringLiteral("받은 파일의 품번(%1)이 지금 품번과 다릅니다. 다시 받거나, "
                              "맞는 파일이면 '이 파일로 저장'을 누르세요.").arg(numbers.join(", ")), true);
        return;
    }
    if (!file.remove())
        m_ignored << name;
    saveTorrent(body, withoutCopyMark(name));
}

void OneJavDownloader::acceptFile()
{
    if (!busy() || m_held.isEmpty())
        return;
    QFile file(m_held);
    if (!file.open(QIODevice::ReadOnly))
    {
        notice(QStringLiteral("받은 파일을 읽을 수 없습니다: %1").arg(file.errorString()), false);
        return;
    }
    const QByteArray body = file.read(maxResponseBytes + 1);
    file.close();
    file.remove();
    const QString name = withoutCopyMark(QFileInfo(m_held).fileName());
    m_held.clear();
    log(QStringLiteral("[%1] 사용자가 품번이 다른 파일의 저장을 선택").arg(m_pending.first()));
    saveTorrent(body, name);
}

void OneJavDownloader::skip()
{
    if (!busy() || (!m_loader && !m_poll.isActive()))
        return;
    if (m_loader)
    {
        m_timer.stop();
        m_loader->abort();
    }
    QString message = QStringLiteral("사용자가 건너뜀");
    if (!m_download.isEmpty() && m_matches.size() > 1)
        message += QStringLiteral(" (파일 %1개 중 %2개 받음)").arg(m_matches.size()).arg(received());
    complete(NumberResult::Status::Skipped, message);
}

void OneJavDownloader::reopen()
{
    if (!busy() || !m_poll.isActive())
        return;
    log(QStringLiteral("[%1] 검색 페이지 다시 열기").arg(m_pending.first()));
    QString error;
    if (!m_chrome->open(searchUrl(), error))
        notice(error, false);
}

void OneJavDownloader::notice(const QString &message, bool canAccept)
{
    log(QStringLiteral("[%1] %2").arg(m_pending.first(), message));
    emit manualNotice(message, canAccept);
}

void OneJavDownloader::log(const QString &message)
{
    m_log.write(message);
}

void OneJavDownloader::saveTorrent(const QByteArray &body, const QString &name)
{
    if (!isTorrent(body))
    {
        fail(Failure::Download, QStringLiteral("유효한 .torrent 응답이 아님"));
        return;
    }
    // Publish a complete file without overwriting a file that is already there.
    const QString path = freePath(m_directory, name);
    QTemporaryFile file(m_directory.filePath(QStringLiteral(".onejav-XXXXXX")));
    if (!file.open() || file.write(body) != body.size() || !file.flush() || !file.rename(path))
    {
        fail(Failure::Save, QStringLiteral("저장 실패: %1").arg(file.errorString()));
        return;
    }
    file.setAutoRemove(false);
    m_savedPaths << path;
    if (m_matches.size() > 1)
    {
        log(QStringLiteral("[%1] 파일 %2/%3 저장: %4")
                .arg(m_pending.first()).arg(m_file + 1).arg(m_matches.size())
                .arg(QDir::toNativeSeparators(m_savedPaths.last())));
    }
    nextFile();
}

// Goes on with the number's next file, or closes the number after its last one.
void OneJavDownloader::nextFile()
{
    if (++m_file < m_matches.size())
    {
        m_download = m_matches.at(m_file);
        m_retries = 0;
        m_timer.start(0);
        return;
    }
    if (!m_errors.isEmpty())
    {
        complete(NumberResult::Status::Failed, failureText(), m_failure);
        return;
    }
    QString message;
    if (m_matches.size() < 2)
        message = QStringLiteral("저장 완료: %1").arg(QDir::toNativeSeparators(m_savedPaths.first()));
    else
    {
        QStringList names;
        for (const QString &path : std::as_const(m_savedPaths))
            names << QFileInfo(path).fileName();
        message = QStringLiteral("저장 완료: 파일 %1개 (%2)").arg(names.size()).arg(names.join(QStringLiteral(", ")));
    }
    complete(NumberResult::Status::Saved, message);
}

QString OneJavDownloader::failureText() const
{
    const QString reasons = m_errors.join(QStringLiteral(", "));
    if (m_download.isEmpty() || m_matches.size() < 2)
        return reasons;
    return QStringLiteral("파일 %1개 중 %2개 받음: %3").arg(m_matches.size()).arg(received()).arg(reasons);
}

// Makes the request that failed again after a rest. False: the failure stands.
bool OneJavDownloader::retry(Failure failure, const QString &reason)
{
    // A refusal, a changed page and a full disk would come out the same again.
    const bool passing = failure == Failure::Connection || failure == Failure::Download
        || failure == Failure::Engine;
    // In a Chrome batch the user makes the requests.
    if (m_chrome || !passing || m_retries >= m_retryLimit)
        return false;
    ++m_retries;
    const QString step = QStringLiteral("%1 · %2초 뒤 다시 시도 (%3/%4)")
                             .arg(reason, QString::number(m_retryDelayMs / 1000.0),
                                  QString::number(m_retries), QString::number(m_retryLimit));
    const int done = m_details.size();
    const int total = m_details.size() + m_pending.size();
    log(QStringLiteral("[%1] %2").arg(m_pending.first(), step));
    if (m_loader)
    {
        m_loader->setStatus(QStringLiteral("OneJAV %1/%2 · %3: %4")
                                .arg(done + 1).arg(total).arg(m_pending.first(), step));
    }
    m_timer.start(m_retryDelayMs); // skip() and cancel() stop it
    // Last, because a slot may cancel the batch.
    emit progress(done, total, QStringLiteral("OneJAV: %1 · %2").arg(m_pending.first(), step));
    return true;
}

void OneJavDownloader::fail(Failure failure, const QString &reason, bool stopBatch, bool permanent)
{
    if (!stopBatch && !permanent && retry(failure, reason))
        return;
    const QString message = m_retries == 0 ? reason
        : QStringLiteral("%1 (%2번 다시 시도함)").arg(reason, QString::number(m_retries));
    // The category of the first problem, or of the one that ends the batch.
    if (stopBatch || m_errors.isEmpty())
        m_failure = failure;
    if (!m_errors.contains(message))
        m_errors << message;
    if (stopBatch)
        m_stopReason = message;
    else if (!m_download.isEmpty())
    {
        // The number's other files can still arrive.
        if (m_matches.size() > 1)
        {
            log(QStringLiteral("[%1] 파일 %2/%3 실패: %4")
                    .arg(m_pending.first()).arg(m_file + 1).arg(m_matches.size()).arg(message));
        }
        nextFile();
        return;
    }
    complete(NumberResult::Status::Failed, failureText(), m_failure);
    if (stopBatch)
        cancel(); // does nothing when this was the last item
}

NumberResult OneJavDownloader::numberResult(NumberResult::Status status) const
{
    NumberResult result;
    result.number = m_pending.first();
    result.status = status;
    result.files = received();
    result.expected = m_download.isEmpty() ? 0 : int(m_matches.size());
    result.error = m_errors.join(QStringLiteral(", "));
    return result;
}

void OneJavDownloader::complete(NumberResult::Status status, const QString &message, Failure failure)
{
    m_poll.stop();
    m_held.clear();
    QString line = message;
    if (status == NumberResult::Status::Saved)
        ++m_saved;
    else if (status == NumberResult::Status::Failed)
    {
        ++m_failed;
        ++m_failures[failure];
        line += QStringLiteral(" [%1]").arg(failureName(failure));
    }
    m_numbers << numberResult(status);
    m_details << QStringLiteral("%1: %2").arg(m_pending.takeFirst(), line);
    log(m_details.last());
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
    m_poll.stop();
    if (m_chrome)
    {
        // The version file is inside the profile that close() deletes.
        const QString version = m_chrome->version();
        if (!version.isEmpty())
            log(QStringLiteral("Chrome 버전: %1").arg(version));
        disconnect(m_chrome, nullptr, this, nullptr);
        m_chrome->close();
        m_chrome = nullptr;
    }
    if (m_loader)
    {
        disconnect(m_loader, nullptr, this, nullptr);
        m_loader->close();
        m_loader = nullptr;
    }
    const int notRun = int(m_pending.size());
    for (int i = 0; i < notRun; ++i)
    {
        NumberResult result;
        if (i == 0)
            result = numberResult(NumberResult::Status::NotRun);
        else
            result.number = m_pending.at(i);
        m_numbers << result;
    }
    m_pending.clear();
    const int skipped = m_details.size() - m_saved - m_failed;
    QString totals = QStringLiteral("작업 %1: 저장 %2건, 건너뜀 %3건, 실패 %4건")
            .arg(cancelled ? QStringLiteral("중단") : QStringLiteral("완료"))
            .arg(m_saved).arg(skipped).arg(m_failed);
    if (notRun > 0)
        totals += QStringLiteral(", 미처리 %1건").arg(notRun);
    log(totals);
    if (!m_failures.isEmpty())
    {
        QStringList counts;
        for (auto it = m_failures.cbegin(); it != m_failures.cend(); ++it)
            counts << QStringLiteral("%1 %2건").arg(failureName(it.key())).arg(it.value());
        log(QStringLiteral("실패 분류: %1").arg(counts.join(QStringLiteral(", "))));
    }
    m_log.close();
    emit finished(m_saved, skipped, m_failed, cancelled, m_details);
}
