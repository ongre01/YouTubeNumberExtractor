#include "WebEngineLoader.h"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWebEngineCertificateError>
#include <QWebEngineDownloadRequest>
#include <QWebEngineGlobalSettings>
#include <QWebEngineLoadingInfo>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <memory>
#include <utility>

namespace
{
constexpr int requestTimeoutMs = 60000;
constexpr qsizetype maxResponseBytes = 8 * 1024 * 1024;
constexpr int challengeChances = 11; // the first try and ten more, then the batch stops
constexpr int maxScriptErrors = 20;
constexpr int maxBlockedMoves = 20;

QString domainName(QWebEngineLoadingInfo::ErrorDomain domain)
{
    switch (domain)
    {
    case QWebEngineLoadingInfo::InternalErrorDomain: return QStringLiteral("내부");
    case QWebEngineLoadingInfo::ConnectionErrorDomain: return QStringLiteral("연결");
    case QWebEngineLoadingInfo::CertificateErrorDomain: return QStringLiteral("인증서");
    case QWebEngineLoadingInfo::DnsErrorDomain: return QStringLiteral("DNS");
    case QWebEngineLoadingInfo::HttpErrorDomain: return QStringLiteral("HTTP");
    default: return QStringLiteral("기타");
    }
}

QString dnsTemplate()
{
    return QStringLiteral("https://chrome.cloudflare-dns.com/dns-query");
}

// Chromium reads these once, so they have to be set before the first profile exists.
bool configureEngine()
{
    // As in the Chrome window: wait for the HTTPS record, which carries the key that
    // encrypts the site name.
    const QByteArray feature = "--enable-features=UseDnsHttpsSvcb:UseDnsHttpsSvcbEnforceSecureResponse/true";
    const QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    if (!flags.contains(feature))
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", (flags + ' ' + feature).trimmed());

    QWebEngineGlobalSettings::DnsMode dns;
    dns.secureMode = QWebEngineGlobalSettings::SecureDnsMode::SecureOnly;
    dns.serverTemplates = {dnsTemplate()};
    return QWebEngineGlobalSettings::setDnsMode(dns);
}

bool sameOrigin(const QUrl &first, const QUrl &second)
{
    const int port = first.scheme() == QStringLiteral("https") ? 443 : 80;
    return first.scheme() == second.scheme()
        && first.host().compare(second.host(), Qt::CaseInsensitive) == 0
        && first.port(port) == second.port(port);
}

// The site hands files over from its own subdomains, e.g. onejav.com to file.onejav.com.
bool sameSite(const QUrl &url, const QUrl &from)
{
    const int port = from.scheme() == QStringLiteral("https") ? 443 : 80;
    return url.scheme() == from.scheme() && url.port(port) == from.port(port)
        && (url.host().compare(from.host(), Qt::CaseInsensitive) == 0
            || url.host().endsWith(QStringLiteral(".") + from.host(), Qt::CaseInsensitive));
}

// An address as it goes into the log: the human check adds one-time tokens to it.
QString logged(QUrl url)
{
    if (url.hasQuery())
    {
        QUrlQuery query(url);
        const auto items = query.queryItems();
        for (const auto &item : items)
        {
            if (item.first.startsWith(QStringLiteral("__cf_chl")))
                query.removeAllQueryItems(item.first);
        }
        url.setQuery(query.isEmpty() ? QString() : query.toString(QUrl::FullyEncoded));
    }
    url.setFragment({});
    url.setUserInfo({});
    return url.toString();
}

// Script errors quote addresses, which can carry tokens, and sometimes IP addresses.
QString scrubbed(QString text)
{
    static const QRegularExpression token(QStringLiteral("__cf_chl[A-Za-z0-9_]*=[^&\\s\"']*"));
    static const QRegularExpression address(QStringLiteral(
        "\\b(?:\\d{1,3}\\.){3}\\d{1,3}\\b|\\b[0-9a-fA-F]{1,4}(?::[0-9a-fA-F]{0,4}){3,7}"));
    text.replace(token, QStringLiteral("__cf_chl=(생략)"));
    text.replace(address, QStringLiteral("(IP 생략)"));
    return text.left(300);
}

QString header(const QMultiMap<QByteArray, QByteArray> &headers, const char *name)
{
    for (auto item = headers.cbegin(); item != headers.cend(); ++item)
    {
        if (item.key().compare(name, Qt::CaseInsensitive) == 0)
            return QString::fromLatin1(item.value());
    }
    return {};
}
}

class WebEngineLoader::Page final : public QWebEnginePage
{
public:
    Page(QWebEngineProfile *profile, WebEngineLoader *loader, QObject *parent)
        : QWebEnginePage(profile, parent)
        , loader(loader)
    {
    }

    WebEngineLoader *loader; // null once the window is closing

protected:
    bool acceptNavigationRequest(const QUrl &url, NavigationType type, bool isMainFrame) override
    {
        // Frames belong to the site's check; only the page itself is held to the address.
        return !isMainFrame || (loader && loader->allows(url, type == NavigationTypeRedirect));
    }

    QWebEnginePage *createWindow(WebWindowType) override
    {
        if (loader)
            loader->log(QStringLiteral("팝업 창 차단"));
        return nullptr;
    }

    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString &message,
                                  int line, const QString &source) override
    {
        if (loader && level == ErrorMessageLevel)
            loader->logScriptError(message, line, source);
    }
};

// Members are destroyed in reverse order: the page, then its profile, then the files.
struct WebEngineLoader::Session : public QObject
{
    using QObject::QObject;

    std::unique_ptr<QTemporaryDir> folder;
    std::unique_ptr<QWebEngineProfile> profile;
    std::unique_ptr<QWidget> window;
    Page *page = nullptr;
    QLabel *status = nullptr;
    QLabel *notice = nullptr;
};

WebEngineLoader::WebEngineLoader(QObject *parent, const QUrl &checkUrl)
    : PageLoader(parent)
    , m_checkUrl(checkUrl)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(requestTimeoutMs);
    connect(&m_timer, &QTimer::timeout, this, &WebEngineLoader::onTimeout);
}

WebEngineLoader::~WebEngineLoader()
{
    close();
    // Windows that are still waiting to be deleted go while this object is whole.
    const auto closing = children();
    for (QObject *child : closing)
    {
        if (auto *session = dynamic_cast<Session *>(child))
            delete session;
    }
}

QUrl WebEngineLoader::defaultCheckUrl()
{
    return QUrl(QStringLiteral("https://crypto.cloudflare.com/cdn-cgi/trace"));
}

QWidget *WebEngineLoader::window() const
{
    return m_session ? m_session->window.get() : nullptr;
}

void WebEngineLoader::present(QWidget &window)
{
    window.show();
}

void WebEngineLoader::attract(QWidget &window)
{
    window.showNormal();
    window.raise();
    window.activateWindow();
    QApplication::alert(&window);
}

bool WebEngineLoader::eventFilter(QObject *watched, QEvent *event)
{
    if (m_session && watched == m_session->window.get() && event->type() == QEvent::Close)
        QTimer::singleShot(0, this, &PageLoader::stopRequested);
    return PageLoader::eventFilter(watched, event);
}

void WebEngineLoader::open()
{
    if (m_session)
        return;
    const bool secureDns = configureEngine();
    m_checked = false;
    m_seenErrors.clear();
    m_blockedMoves = 0;
    m_session = new Session(this);
    m_session->folder = std::make_unique<QTemporaryDir>(
        QDir::temp().filePath(QStringLiteral("OneJav-Web-XXXXXX")));
    m_session->profile = std::make_unique<QWebEngineProfile>(); // off the record
    m_session->window = std::make_unique<QWidget>();

    QWidget *window = m_session->window.get();
    window->setWindowTitle(QStringLiteral("OneJAV 내장 브라우저"));
    window->setAttribute(Qt::WA_QuitOnClose, false);
    auto *layout = new QVBoxLayout(window);
    m_session->status = new QLabel(m_statusText, window);
    m_session->status->setTextFormat(Qt::PlainText);
    m_session->status->setWordWrap(true);
    m_session->notice = new QLabel(window);
    m_session->notice->setWordWrap(true);
    m_session->notice->setStyleSheet(QStringLiteral("font-weight: bold; color: #b00020;"));
    m_session->notice->hide();

    auto *view = new QWebEngineView(window);
    auto *page = new Page(m_session->profile.get(), this, view);
    view->setPage(page);
    // A failed load is reported to the log, not replaced by the engine's own error page.
    page->settings()->setAttribute(QWebEngineSettings::ErrorPageEnabled, false);
    m_session->page = page;

    layout->addWidget(m_session->status);
    layout->addWidget(m_session->notice);
    layout->addWidget(view, 1);
    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    auto *skipButton = new QPushButton(QStringLiteral("건너뛰기"), window);
    auto *stopButton = new QPushButton(QStringLiteral("중단"), window);
    buttons->addWidget(skipButton);
    buttons->addWidget(stopButton);
    layout->addLayout(buttons);
    // Queued, so that closing the window never happens inside its own button.
    connect(skipButton, &QPushButton::clicked, this, &PageLoader::skipRequested, Qt::QueuedConnection);
    connect(stopButton, &QPushButton::clicked, this, &PageLoader::stopRequested, Qt::QueuedConnection);
    window->installEventFilter(this);

    connect(m_session->profile.get(), &QWebEngineProfile::downloadRequested,
            this, &WebEngineLoader::onDownloadRequested);
    connect(page, &QWebEnginePage::loadingChanged, this, &WebEngineLoader::onLoadingChanged);
    connect(page, &QWebEnginePage::certificateError, this, [this](const QWebEngineCertificateError &error)
    {
        log(QStringLiteral("인증서 오류: %1 (%2)").arg(error.description(), logged(error.url())));
    });
    connect(page, &QWebEnginePage::renderProcessTerminated, this,
            [this](QWebEnginePage::RenderProcessTerminationStatus status, int code)
    {
        const QString message = QStringLiteral("엔진 화면 프로세스 종료 (상태 %1, 코드 %2)")
                                    .arg(int(status)).arg(code);
        if (status == QWebEnginePage::NormalTerminationStatus || m_state == State::Idle)
            log(message);
        else
            fail(Failure::Engine, message);
    });

    log(QStringLiteral("내장 브라우저: WebEngine %1, Chromium %2 (보안 패치 %3)")
            .arg(QString::fromLatin1(qWebEngineVersion()), QString::fromLatin1(qWebEngineChromiumVersion()),
                 QString::fromLatin1(qWebEngineChromiumSecurityPatchVersion())));
    log(QStringLiteral("User-Agent: %1").arg(m_session->profile->httpUserAgent()));
    log(QStringLiteral("보안 DNS: %1 (%2)")
            .arg(secureDns ? QStringLiteral("전용 모드") : QStringLiteral("설정 실패"), dnsTemplate()));
    log(QStringLiteral("Chromium 인자: %1").arg(qEnvironmentVariable("QTWEBENGINE_CHROMIUM_FLAGS")));

    const QRect area = window->screen()->availableGeometry();
    window->resize(qMin(1100, area.width()), qMin(820, area.height() - 40));
    present(*window);
}

void WebEngineLoader::loadPage(const QUrl &url)
{
    start(url, false);
}

void WebEngineLoader::loadFile(const QUrl &url)
{
    start(url, true);
}

void WebEngineLoader::setStatus(const QString &text)
{
    m_statusText = text;
    if (m_session)
        m_session->status->setText(text);
}

void WebEngineLoader::start(const QUrl &url, bool file)
{
    abort();
    open();
    m_target = url;
    m_wantFile = file;
    m_challenges = 0;
    if (!m_session->folder->isValid())
    {
        fail(Failure::Engine, QStringLiteral("임시 폴더 생성 실패: %1").arg(m_session->folder->errorString()), true);
        return;
    }
    if (!m_checked && m_checkUrl.isValid())
    {
        m_checked = true;
        m_state = State::Checking;
        navigate(m_checkUrl);
        return;
    }
    startTarget();
}

void WebEngineLoader::startTarget()
{
    m_state = State::Loading;
    navigate(m_target);
}

void WebEngineLoader::navigate(const QUrl &url)
{
    m_current = url;
    m_redirect = url;
    m_rejected.clear();
    m_clock.start();
    m_timer.start();
    log(QStringLiteral("이동: %1").arg(logged(url)));
    m_session->page->load(url);
}

bool WebEngineLoader::allows(const QUrl &url, bool redirect)
{
    if (url.scheme() == QStringLiteral("about"))
        return true;
    if (redirect && sameSite(url, m_current))
    {
        m_redirect = url;
        log(QStringLiteral("넘김: %1").arg(logged(url)));
        return true;
    }
    // The site's own check submits to the shown address or to Cloudflare's path.
    if (matches(url) || ((sameOrigin(url, m_current) || sameOrigin(url, m_redirect))
                         && url.path().startsWith(QStringLiteral("/cdn-cgi/"))))
        return true;
    m_rejected = url;
    if (++m_blockedMoves <= maxBlockedMoves)
        log(QStringLiteral("차단한 이동: %1").arg(logged(url)));
    if (redirect && (m_state == State::Loading || m_state == State::Challenged))
    {
        // Not from inside the engine's own navigation callback.
        const QString host = url.host();
        QTimer::singleShot(0, this, [this, host, generation = m_generation]()
        {
            if (generation == m_generation && m_state != State::Idle)
                fail(Failure::Blocked, QStringLiteral("다른 사이트로 넘기려 해 막음 (%1)").arg(host));
        });
    }
    return false;
}

bool WebEngineLoader::matches(const QUrl &url) const
{
    return (sameOrigin(url, m_current) && url.path() == m_current.path())
        || (sameOrigin(url, m_redirect) && url.path() == m_redirect.path());
}

void WebEngineLoader::onLoadingChanged(const QWebEngineLoadingInfo &info)
{
    if (m_state == State::Idle || m_state == State::Reading || m_state == State::Downloading)
        return;
    if (info.status() == QWebEngineLoadingInfo::LoadStartedStatus)
    {
        // The check page reloads by itself once it has been passed.
        if (m_state == State::Challenged)
        {
            m_state = State::Loading;
            m_clock.start();
            m_timer.start();
        }
        return;
    }
    // A stopped load is a blocked move or a navigation that turns into a download.
    if (info.status() == QWebEngineLoadingInfo::LoadStoppedStatus || info.url() == m_rejected
        || !matches(info.url()))
        return;

    const bool loaded = info.status() == QWebEngineLoadingInfo::LoadSucceededStatus;
    const bool http = info.errorDomain() == QWebEngineLoadingInfo::HttpStatusCodeDomain;
    const int code = http ? info.errorCode() : 0;
    const auto headers = info.responseHeaders();
    QStringList details{code ? QStringLiteral("HTTP %1").arg(code) : QStringLiteral("HTTP 상태 없음"),
                        QStringLiteral("%1초").arg(m_clock.elapsed() / 1000.0, 0, 'f', 1)};
    for (const char *name : {"server", "cf-mitigated", "cf-ray", "content-type", "retry-after"})
    {
        const QString value = header(headers, name);
        if (!value.isEmpty())
            details << QStringLiteral("%1=%2").arg(QString::fromLatin1(name), value);
    }
    if (!loaded && !http)
    {
        details << QStringLiteral("%1 오류 %2 %3")
                       .arg(domainName(info.errorDomain())).arg(info.errorCode()).arg(info.errorString());
    }
    log(QStringLiteral("응답: %1").arg(details.join(QStringLiteral(", "))));

    if (m_state == State::Checking)
    {
        onChecked(loaded);
        return;
    }
    if (header(headers, "cf-mitigated").compare(QStringLiteral("challenge"), Qt::CaseInsensitive) == 0)
    {
        onChallenge(code);
        return;
    }
    if (loaded && code < 400)
    {
        onPage(info.url());
        return;
    }
    const Failure failure = failureOfStatus(code);
    const QString message = failure == Failure::RateLimit ? QStringLiteral("요청 한도 초과 (HTTP 429)")
        : code == 0 ? QStringLiteral("연결 실패: %1").arg(info.errorString())
                    : QStringLiteral("요청 실패 (HTTP %1)").arg(code);
    fail(failure, message, failure == Failure::RateLimit);
}

void WebEngineLoader::onChecked(bool loaded)
{
    m_state = State::Reading;
    const QPointer<WebEngineLoader> self(this);
    const int generation = m_generation;
    const auto report = [self, generation](const QString &text)
    {
        if (!self || generation != self->m_generation)
            return;
        // Only these three: the page also shows the user's IP address.
        QStringList found;
        for (const auto &key : {QStringLiteral("http"), QStringLiteral("tls"), QStringLiteral("sni")})
        {
            const QRegularExpression line(QStringLiteral("^%1=([A-Za-z0-9./]+)\\s*$").arg(key),
                                          QRegularExpression::MultilineOption);
            const auto match = line.match(text);
            if (match.hasMatch())
                found << key + '=' + match.captured(1);
        }
        self->log(QStringLiteral("접속 점검: %1")
                      .arg(found.isEmpty() ? QStringLiteral("결과 없음") : found.join(QStringLiteral(", "))));
        self->startTarget();
    };
    if (loaded)
        m_session->page->toPlainText(report);
    else
        QTimer::singleShot(0, this, [report]() { report(QString()); });
}

void WebEngineLoader::onChallenge(int status)
{
    if (++m_challenges == 1)
        m_challengeClock.start();
    log(QStringLiteral("접속 확인 화면 %1번째 (HTTP %2)").arg(m_challenges).arg(status));
    if (m_challenges > challengeChances)
    {
        fail(Failure::Challenge, QStringLiteral("접속 확인 화면이 %1번 반복됨").arg(m_challenges), true);
        return;
    }
    m_state = State::Challenged;
    m_timer.stop(); // the user takes as long as it takes
    showNotice(QStringLiteral("사이트의 사람 확인 화면입니다 (%1/%2). 직접 통과해 주세요. 통과하면 자동으로 이어 갑니다.")
                   .arg(m_challenges).arg(challengeChances));
    attract(*m_session->window);
}

void WebEngineLoader::logPassedCheck()
{
    if (m_challenges > 0)
    {
        log(QStringLiteral("접속 확인 통과: 확인 화면 %1번, %2초")
                .arg(m_challenges).arg(m_challengeClock.elapsed() / 1000.0, 0, 'f', 1));
    }
    m_challenges = 0;
    showNotice({});
}

void WebEngineLoader::onPage(const QUrl &url)
{
    logPassedCheck();
    if (m_wantFile)
    {
        fail(Failure::Download, QStringLiteral("파일 대신 웹 페이지가 옴"));
        return;
    }
    m_state = State::Reading;
    m_timer.start();
    const QPointer<WebEngineLoader> self(this);
    m_session->page->toHtml([self, url, generation = m_generation](const QString &html)
    {
        if (!self || generation != self->m_generation || self->m_state != State::Reading)
            return;
        const QByteArray body = html.toUtf8();
        if (body.size() > maxResponseBytes)
        {
            self->fail(Failure::PageFormat, QStringLiteral("응답 크기 제한(8 MiB) 초과"));
            return;
        }
        self->log(QStringLiteral("페이지 읽음: %1 bytes").arg(body.size()));
        self->succeed(url, body);
    });
}

void WebEngineLoader::onDownloadRequested(QWebEngineDownloadRequest *download)
{
    if (!m_session || download->page() != m_session->page)
        return; // not accepted, so the engine drops it
    const bool expected = m_wantFile && (m_state == State::Loading || m_state == State::Challenged)
        && matches(download->url());
    if (!expected)
    {
        log(QStringLiteral("요청하지 않은 다운로드 차단: %1").arg(logged(download->url())));
        // The requested page itself came as a file: no page will follow to answer with.
        const bool insteadOfPage = !m_wantFile && m_state == State::Loading && matches(download->url());
        download->cancel();
        if (insteadOfPage)
            fail(Failure::PageFormat, QStringLiteral("웹 페이지 대신 파일이 옴"));
        return;
    }
    logPassedCheck();
    if (download->totalBytes() > maxResponseBytes)
    {
        download->cancel();
        fail(Failure::Download, QStringLiteral("파일 크기 제한(8 MiB) 초과"), false, true);
        return;
    }
    m_download = download;
    m_state = State::Downloading;
    m_timer.start();
    download->setDownloadDirectory(m_session->folder->path());
    download->setDownloadFileName(QStringLiteral("%1.torrent").arg(m_generation));
    connect(download, &QWebEngineDownloadRequest::receivedBytesChanged, this, [this, download]()
    {
        if (download != m_download)
            return;
        if (download->receivedBytes() > maxResponseBytes)
            fail(Failure::Download, QStringLiteral("파일 크기 제한(8 MiB) 초과"), false, true);
        else
            m_timer.start();
    });
    connect(download, &QWebEngineDownloadRequest::stateChanged, this,
            [this, download]() { onDownloadState(download); });
    const qint64 size = download->totalBytes();
    log(QStringLiteral("다운로드 시작: %1, %2, %3")
            .arg(download->suggestedFileName(), download->mimeType(),
                 size > 0 ? QStringLiteral("%1 bytes").arg(size) : QStringLiteral("크기 미상")));
    download->accept();
}

void WebEngineLoader::onDownloadState(QWebEngineDownloadRequest *download)
{
    if (download != m_download || download->state() == QWebEngineDownloadRequest::DownloadInProgress)
        return;
    m_download = nullptr;
    if (download->state() != QWebEngineDownloadRequest::DownloadCompleted)
    {
        fail(Failure::Download, QStringLiteral("다운로드 중단: %1").arg(download->interruptReasonString()));
        return;
    }
    QFile file(QDir(download->downloadDirectory()).filePath(download->downloadFileName()));
    if (!file.open(QIODevice::ReadOnly))
    {
        fail(Failure::Download, QStringLiteral("받은 파일을 읽을 수 없음: %1").arg(file.errorString()));
        return;
    }
    const QByteArray body = file.read(maxResponseBytes + 1);
    file.remove();
    if (body.size() > maxResponseBytes)
    {
        fail(Failure::Download, QStringLiteral("파일 크기 제한(8 MiB) 초과"), false, true);
        return;
    }
    log(QStringLiteral("다운로드 완료: %1 bytes").arg(body.size()));
    succeed(download->url(), body);
}

void WebEngineLoader::onTimeout()
{
    if (m_state == State::Idle || m_state == State::Challenged)
        return;
    const bool checking = m_current == m_checkUrl && (m_state == State::Checking || m_state == State::Reading);
    if (checking)
    {
        log(QStringLiteral("접속 점검: 응답 없음"));
        m_session->page->triggerAction(QWebEnginePage::Stop);
        ++m_generation; // a late answer of the check is of no use
        startTarget();
        return;
    }
    const QString time = QString::number(m_timer.interval() / 1000.0);
    fail(m_state == State::Downloading ? Failure::Download : Failure::Connection,
         QStringLiteral("%1초 안에 끝나지 않음").arg(time));
    m_session->page->triggerAction(QWebEnginePage::Stop);
}

void WebEngineLoader::logScriptError(const QString &message, int line, const QString &source)
{
    const QUrl from = QUrl(source).adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment);
    if (from == m_checkUrl) // the check page only complains about the engine's own viewer
        return;
    // Widgets repeat themselves; each message is worth one line.
    const QString text = scrubbed(message);
    if (m_seenErrors.contains(text) || m_seenErrors.size() >= maxScriptErrors)
        return;
    m_seenErrors.insert(text);
    log(QStringLiteral("화면 스크립트 오류: %1 (%2:%3)").arg(text, logged(from), QString::number(line)));
}

void WebEngineLoader::succeed(const QUrl &url, const QByteArray &body)
{
    m_timer.stop();
    m_state = State::Idle;
    PageResult result;
    result.url = url;
    result.body = body;
    deliver(result);
}

void WebEngineLoader::fail(Failure failure, const QString &error, bool stopBatch, bool permanent)
{
    m_timer.stop();
    m_state = State::Idle;
    if (QWebEngineDownloadRequest *download = m_download.data())
    {
        m_download = nullptr;
        download->cancel();
    }
    showNotice({});
    log(QStringLiteral("실패: %1").arg(error));
    PageResult result;
    result.url = m_target;
    result.failure = failure;
    result.error = error;
    result.stopBatch = stopBatch;
    result.permanent = permanent;
    deliver(result);
}

void WebEngineLoader::deliver(const PageResult &result)
{
    // From a clean stack: the receiver may close this window.
    QTimer::singleShot(0, this, [this, result, generation = m_generation]()
    {
        if (generation == m_generation)
            emit finished(result);
    });
}

void WebEngineLoader::showNotice(const QString &text)
{
    if (!m_session)
        return;
    m_session->notice->setText(text);
    m_session->notice->setVisible(!text.isEmpty());
}

void WebEngineLoader::log(const QString &line)
{
    emit logLine(line);
}

void WebEngineLoader::abort()
{
    ++m_generation;
    m_timer.stop();
    const bool active = m_state != State::Idle;
    m_state = State::Idle;
    if (QWebEngineDownloadRequest *download = m_download.data())
    {
        m_download = nullptr;
        download->cancel();
    }
    if (m_session && active)
        m_session->page->triggerAction(QWebEnginePage::Stop);
    showNotice({});
}

void WebEngineLoader::close()
{
    abort();
    if (!m_session)
        return;
    Session *session = std::exchange(m_session, nullptr);
    session->window->removeEventFilter(this);
    session->page->loader = nullptr;
    session->page->disconnect(this);
    session->profile->disconnect(this);
    session->window->hide();
    session->deleteLater();
}
