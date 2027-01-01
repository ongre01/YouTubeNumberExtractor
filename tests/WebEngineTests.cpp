#include "OneJavDownloader.h"
#include "RunLog.h"
#include "WebEngineLoader.h"

#include <QLabel>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QWidget>

#include <QtTest>
#include <functional>
#include <optional>

namespace
{
// A stand-in for the site on this PC.
class Site : public QTcpServer
{
public:
    struct Answer
    {
        int status = 200;
        QByteArray headers = "Content-Type: text/html; charset=utf-8\r\n";
        QByteArray body;
        bool silent = false; // never answers
    };
    // The argument counts the requests for that path.
    QHash<QByteArray, std::function<Answer(int)>> pages;
    QHash<QByteArray, int> hits;

    Site()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]()
        {
            while (QTcpSocket *socket = nextPendingConnection())
            {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
            }
        });
    }

    void set(const QByteArray &path, const Answer &answer)
    {
        pages[path] = [answer](int) { return answer; };
    }

    QUrl url(const QString &path, const QString &host = QStringLiteral("127.0.0.1")) const
    {
        return QUrl(QStringLiteral("http://%1:%2%3").arg(host).arg(serverPort()).arg(path));
    }

private:
    void read(QTcpSocket *socket)
    {
        QByteArray &request = m_requests[socket];
        request += socket->readAll();
        if (!request.contains("\r\n\r\n"))
            return;
        const QByteArray path = request.split(' ').value(1).split('?').first();
        m_requests.remove(socket);
        Answer answer;
        answer.status = 404;
        if (pages.contains(path))
            answer = pages.value(path)(++hits[path]);
        if (answer.silent)
            return;
        socket->write("HTTP/1.1 " + QByteArray::number(answer.status) + " Status\r\n" + answer.headers
                      + "Cache-Control: no-store\r\nContent-Length: " + QByteArray::number(answer.body.size())
                      + "\r\nConnection: close\r\n\r\n" + answer.body);
        socket->disconnectFromHost();
    }

    QHash<QTcpSocket *, QByteArray> m_requests;
};

Site::Answer page(const QByteArray &body, int status = 200)
{
    Site::Answer answer;
    answer.status = status;
    answer.body = "<html><body>" + body + "</body></html>";
    return answer;
}

// Cloudflare's check page; the script stands in for the user passing it.
Site::Answer challenge(const QByteArray &script = "location.reload()")
{
    Site::Answer answer = page("check<script>setTimeout(() => " + script + ", 500)</script>", 403);
    answer.headers += "cf-mitigated: challenge\r\ncf-ray: test-ICN\r\n";
    return answer;
}

Site::Answer redirect(const QUrl &to)
{
    Site::Answer answer;
    answer.status = 302;
    answer.headers = "Location: " + to.toEncoded() + "\r\n";
    return answer;
}

Site::Answer attachment(const QByteArray &body)
{
    Site::Answer answer;
    answer.headers = "Content-Type: application/x-bittorrent\r\nContent-Disposition: attachment\r\n";
    answer.body = body;
    return answer;
}

const QByteArray torrent = QByteArray("d4:infod6:lengthi1e4:name1:x12:piece lengthi16384e6:pieces20:")
                           + QByteArray(20, '\0') + "ee";

// Keeps the test windows off the screen and out of the user's way.
class OffscreenLoader : public WebEngineLoader
{
public:
    explicit OffscreenLoader(const QUrl &checkUrl = QUrl())
        : WebEngineLoader(nullptr, checkUrl)
    {
        connect(this, &PageLoader::logLine, this, [this](const QString &line) { lines << line; });
    }
    QStringList lines;
    QString text() const { return lines.join('\n'); }

protected:
    void present(QWidget &window) override
    {
        window.setAttribute(Qt::WA_ShowWithoutActivating);
        window.move(-32000, -32000);
        window.show();
    }
    void attract(QWidget &) override {}
};

// Starts a load and waits for its answer, or until the given condition gives up.
std::optional<PageResult> waitFor(PageLoader &loader, const std::function<void()> &load,
                                  int timeout = 30000, const bool *giveUp = nullptr)
{
    std::optional<PageResult> result;
    const auto connection = QObject::connect(&loader, &PageLoader::finished, &loader,
                                             [&result](const PageResult &answer) { result = answer; });
    load();
    (void)QTest::qWaitFor([&]() { return result.has_value() || (giveUp && *giveUp); }, timeout);
    QObject::disconnect(connection);
    return result;
}

QStringList downloadFolders()
{
    return QDir::temp().entryList({QStringLiteral("OneJav-Web-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
}

// The first link on a search page that belongs to the number, as the app matches it.
QUrl matchingLink(const QUrl &pageUrl, const QByteArray &body, const QString &number, int *all, int *matched)
{
    // No raw strings here: qmake's moc scanner loses count of the quotes in them.
    static const QRegularExpression anchor(
        QStringLiteral("<a\\b[^>]*?\\shref\\s*=\\s*([\\x22'])([^\\x22'<>]+)\\1"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression downloadPath(
        QStringLiteral("^/torrent/([^/]+)/download/[0-9]+/[^/]+\\.torrent$"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression digits(QStringLiteral("(?<![0-9])([0-9]{7,8})(?![0-9])"));

    QSet<QUrl> links;
    QUrl first;
    *all = *matched = 0;
    auto anchors = anchor.globalMatch(QString::fromUtf8(body));
    while (anchors.hasNext())
    {
        const QString href = anchors.next().captured(2).replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        const QUrl url = pageUrl.resolved(QUrl(href, QUrl::StrictMode));
        const auto match = downloadPath.match(url.path());
        if (!match.hasMatch() || url.host() != pageUrl.host() || links.contains(url))
            continue;
        links.insert(url);
        ++*all;
        QString slug = match.captured(1);
        if (slug.startsWith(QStringLiteral("fc2"), Qt::CaseInsensitive))
            slug.remove(0, 3);
        if (digits.match(slug).captured(1) != number)
            continue;
        ++*matched;
        if (first.isEmpty())
            first = url;
    }
    return first;
}
}

class WebEngineTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // The same names as the app, so that its log folder is used.
        QCoreApplication::setOrganizationName(QStringLiteral("LocalTools"));
        QCoreApplication::setApplicationName(QStringLiteral("YouTubeNumberExtractor"));
        QCoreApplication::setApplicationVersion(QStringLiteral("1.2"));
        m_folders = downloadFolders();
    }

    void readsThePageAfterTheCheckIsPassed()
    {
        Site site;
        site.pages["/search/1234567"] = [](int hit)
        {
            // Passing the check comes back with a one-time token in the address.
            return hit == 1 ? challenge("location.replace('?__cf_chl_tk=SECRET-TOKEN')")
                            : page("<a href='/torrent/1234567/download/1/a.torrent'>Download</a>");
        };
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); });
        QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        QVERIFY(result->body.contains("/torrent/1234567/download/1/a.torrent"));
        QCOMPARE(site.hits.value("/search/1234567"), 2);
        const QString log = loader.text();
        for (const auto &expected : {QStringLiteral("내장 브라우저: WebEngine"), QStringLiteral("User-Agent: "),
                                     QStringLiteral("보안 DNS: 전용 모드"), QStringLiteral("cf-mitigated=challenge"),
                                     QStringLiteral("cf-ray=test-ICN"), QStringLiteral("접속 확인 화면 1번째 (HTTP 403)"),
                                     QStringLiteral("접속 확인 통과: 확인 화면 1번"), QStringLiteral("HTTP 200")})
            QVERIFY2(log.contains(expected), qPrintable(expected + "\n" + log));
        QVERIFY2(!log.contains("SECRET-TOKEN"), qPrintable(log));
    }

    void stopsWhenTheCheckKeepsComingBack()
    {
        Site site;
        site.set("/search/1234567", challenge());
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); }, 90000);
        QVERIFY2(result && result->failure == Failure::Challenge, qPrintable(loader.text()));
        QVERIFY(result->stopBatch);
        // Eleven chances to pass, then the screen that ends it.
        QCOMPARE(site.hits.value("/search/1234567"), 12);
        QVERIFY2(result->error.contains(QStringLiteral("12번")), qPrintable(result->error));
    }

    void showsWhichChanceTheCheckIsOn()
    {
        Site site;
        site.set("/search/1234567", challenge("0")); // nobody passes it
        OffscreenLoader loader;
        loader.loadPage(site.url("/search/1234567"));
        const auto shown = [&loader]()
        {
            QStringList texts;
            if (loader.window())
            {
                const auto labels = loader.window()->findChildren<QLabel *>();
                for (const QLabel *label : labels)
                    texts << label->text();
            }
            return texts.join('\n');
        };
        QTRY_VERIFY_WITH_TIMEOUT(shown().contains(QStringLiteral("(1/11)")), 30000);
    }

    void triesAgainWhenTheServerDoesNotAnswer()
    {
        Site site;
        site.pages["/search/1234567"] = [](int hit)
        {
            Site::Answer answer = page("<a href='/torrent/1234567/download/1/a.torrent'>Download</a>");
            answer.silent = hit == 1;
            return answer;
        };
        site.set("/torrent/1234567/download/1/a.torrent", attachment(torrent));

        QTemporaryDir folder;
        QTemporaryDir logs;
        QVERIFY(folder.isValid() && logs.isValid());
        QNetworkAccessManager network;
        OneJavDownloader downloader(network, nullptr, site.url("/"));
        downloader.setLogDirectory(logs.path());
        downloader.setRetryPolicy(1, 500);
        OffscreenLoader loader;
        loader.setTimeout(3000);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        NumberCandidate candidate;
        candidate.code = QStringLiteral("1234567");
        QVector<VideoResult> results(1);
        results[0].candidates << candidate;
        QString error;
        QVERIFY2(downloader.start(results, folder.path(), error, nullptr, &loader), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 60000);

        QVERIFY2(finished.first().at(0).toInt() == 1,
                 qPrintable(finished.first().at(4).toStringList().join('\n')));
        QCOMPARE(site.hits.value("/search/1234567"), 2);
        QFile saved(folder.filePath("a.torrent"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), torrent);
        QFile logFile(downloader.logPath());
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        const QString log = QString::fromUtf8(logFile.readAll());
        QVERIFY2(log.contains(QStringLiteral("3초 안에 끝나지 않음 · 0.5초 뒤 다시 시도 (1/1)")), qPrintable(log));
    }

    void reportsWhyAPageFailed_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("failure");
        QTest::addColumn<bool>("stops");
        QTest::newRow("rate limit") << 429 << QByteArray("slow down") << int(Failure::RateLimit) << true;
        QTest::newRow("refused") << 403 << QByteArray("denied") << int(Failure::Blocked) << false;
        QTest::newRow("missing") << 404 << QByteArray("none") << int(Failure::PageFormat) << false;
        QTest::newRow("server error") << 500 << QByteArray("oops") << int(Failure::Connection) << false;
        QTest::newRow("empty refusal") << 403 << QByteArray() << int(Failure::Blocked) << false;
    }

    void reportsWhyAPageFailed()
    {
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        QFETCH(int, failure);
        QFETCH(bool, stops);
        Site site;
        Site::Answer answer;
        answer.status = status;
        answer.body = body;
        site.set("/search/1234567", answer);
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); });
        QVERIFY2(result, qPrintable(loader.text()));
        QVERIFY2(int(result->failure) == failure, qPrintable(loader.text()));
        QCOMPARE(result->stopBatch, stops);
        QVERIFY2(result->error.contains(QString::number(status)), qPrintable(result->error));
    }

    void reportsAServerThatIsNotThere()
    {
        QTcpServer closed;
        QVERIFY(closed.listen(QHostAddress::LocalHost));
        const QUrl url(QStringLiteral("http://127.0.0.1:%1/search/1234567").arg(closed.serverPort()));
        closed.close();
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(url); });
        QVERIFY2(result && result->failure == Failure::Connection, qPrintable(loader.text()));
        QVERIFY2(result->error.startsWith(QStringLiteral("연결 실패")), qPrintable(result->error));
    }

    void givesUpOnASilentServer()
    {
        Site site;
        Site::Answer answer;
        answer.silent = true;
        site.set("/search/1234567", answer);
        OffscreenLoader loader;
        loader.setTimeout(1500);
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); }, 10000);
        QVERIFY2(result && result->failure == Failure::Connection, qPrintable(loader.text()));
        QVERIFY2(result->error.contains(QStringLiteral("1.5초")), qPrintable(result->error));
    }

    void savesTheRequestedFile()
    {
        Site site;
        site.set("/torrent/1234567/download/1/a.torrent", attachment(torrent));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]()
        {
            loader.loadFile(site.url("/torrent/1234567/download/1/a.torrent"));
        });
        QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        QCOMPARE(result->body, torrent);
        QVERIFY2(loader.text().contains(QStringLiteral("다운로드 시작: a.torrent")), qPrintable(loader.text()));
    }

    void savesAFileThatAsksForTheCheckFirst()
    {
        Site site;
        site.pages["/torrent/1234567/download/1/a.torrent"] = [](int hit)
        {
            return hit == 1 ? challenge() : attachment(torrent);
        };
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]()
        {
            loader.loadFile(site.url("/torrent/1234567/download/1/a.torrent"));
        });
        QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        QCOMPARE(result->body, torrent);
        QVERIFY2(loader.text().contains(QStringLiteral("접속 확인 통과")), qPrintable(loader.text()));
    }

    // The real site hands its files over from a subdomain: onejav.com -> file.onejav.com.
    void followsTheSiteToItsFileServer()
    {
        Site site;
        site.set("/torrent/1234567/download/1/a.torrent",
                 redirect(site.url("/torrents/abc/a.torrent", "file.localhost")));
        site.set("/torrents/abc/a.torrent", attachment(torrent));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]()
        {
            loader.loadFile(site.url("/torrent/1234567/download/1/a.torrent", "localhost"));
        });
        QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        QCOMPARE(result->body, torrent);
    }

    void blocksARedirectToAnotherSite()
    {
        Site site;
        site.set("/torrent/1234567/download/1/a.torrent",
                 redirect(site.url("/torrents/abc/a.torrent")));
        site.set("/torrents/abc/a.torrent", attachment(torrent));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]()
        {
            loader.loadFile(site.url("/torrent/1234567/download/1/a.torrent", "localhost"));
        });
        QVERIFY2(result && result->failure == Failure::Blocked, qPrintable(loader.text()));
        QCOMPARE(site.hits.value("/torrents/abc/a.torrent"), 0);
    }

    void rejectsAPageInPlaceOfAFile()
    {
        Site site;
        site.set("/torrent/1234567/download/1/a.torrent", page("Access denied"));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]()
        {
            loader.loadFile(site.url("/torrent/1234567/download/1/a.torrent"));
        });
        QVERIFY2(result && result->failure == Failure::Download, qPrintable(loader.text()));
    }

    void rejectsAFileInPlaceOfAPage()
    {
        Site site;
        site.set("/search/1234567", attachment(torrent));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); }, 10000);
        QVERIFY2(result && result->failure == Failure::PageFormat, qPrintable(loader.text()));
    }

    void staysOnTheRequestedPage()
    {
        Site site;
        site.set("/search/1234567", page(
            "<a id='d' href='/other.torrent'>ad</a><script>"
            "setTimeout(() => document.getElementById('d').click(), 100);"
            "setTimeout(() => window.open('/popup'), 200);"
            "setTimeout(() => location.href = 'http://other.invalid/', 300);</script>"));
        site.set("/other.torrent", attachment(torrent));
        site.set("/popup", page("popup"));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); });
        QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        QTest::qWait(1000);
        QCOMPARE(site.hits.value("/other.torrent"), 0);
        QCOMPARE(site.hits.value("/popup"), 0);
        QVERIFY2(loader.text().contains(QStringLiteral("차단한 이동")), qPrintable(loader.text()));
    }

    void recordsTheConnectionCheckWithoutTheAddress()
    {
        Site site;
        Site::Answer trace;
        trace.headers = "Content-Type: text/plain\r\nContent-Security-Policy: default-src 'self'\r\n";
        trace.body = "fl=1\nip=203.0.113.9\nhttp=http/2\ntls=TLSv1.3\nsni=encrypted\n";
        site.set("/cdn-cgi/trace", trace);
        site.set("/search/1234567", page("<a href='/a'>a</a>"));
        OffscreenLoader loader(site.url("/cdn-cgi/trace"));
        for (int i = 0; i < 2; ++i)
        {
            const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); });
            QVERIFY2(result && result->failure == Failure::None, qPrintable(loader.text()));
        }
        QCOMPARE(site.hits.value("/cdn-cgi/trace"), 1); // once per window
        QTest::qWait(500); // script errors arrive late
        const QString log = loader.text();
        QVERIFY2(!log.contains(QStringLiteral("화면 스크립트 오류")), qPrintable(log));
        QVERIFY2(log.contains(QStringLiteral("접속 점검: http=http/2, tls=TLSv1.3, sni=encrypted")), qPrintable(log));
        QVERIFY2(!log.contains("203.0.113.9"), qPrintable(log));
    }

    void keepsAddressesAndTokensOutOfScriptErrors()
    {
        Site site;
        site.set("/search/1234567", page(
            "<script>for (let i = 0; i < 3; ++i)"
            " console.error('from 203.0.113.9 and 2001:db8::17 ?__cf_chl_tk=SECRET-TOKEN')</script>"));
        OffscreenLoader loader;
        const auto result = waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); });
        QVERIFY2(result, qPrintable(loader.text()));
        QTRY_VERIFY(loader.text().contains(QStringLiteral("화면 스크립트 오류")));
        QTest::qWait(500);
        QCOMPARE(loader.text().count(QStringLiteral("화면 스크립트 오류")), 1); // repeats once only
        for (const auto *secret : {"203.0.113.9", "2001:db8", "SECRET-TOKEN"})
            QVERIFY2(!loader.text().contains(secret), qPrintable(loader.text()));
    }

    void closingTheWindowAsksToStop()
    {
        Site site;
        site.set("/search/1234567", page("<a href='/a'>a</a>"));
        OffscreenLoader loader;
        QSignalSpy stop(&loader, &PageLoader::stopRequested);
        QVERIFY(waitFor(loader, [&]() { loader.loadPage(site.url("/search/1234567")); }));
        QVERIFY(loader.window());
        loader.window()->close();
        QTRY_COMPARE(stop.size(), 1);
        loader.close();
        QVERIFY(!loader.window());
    }

    // The downloader and the real browser together, against the stand-in site.
    void downloadsABatchThroughTheBrowser()
    {
        Site site;
        site.pages["/search/1234567"] = [](int hit)
        {
            return hit == 1 ? challenge()
                            : page("<a href='/torrent/fc2ppv1234567/download/1/a.torrent'>Download</a>");
        };
        site.set("/torrent/fc2ppv1234567/download/1/a.torrent",
                 redirect(site.url("/torrents/abc/a.torrent", "file.localhost")));
        site.set("/torrents/abc/a.torrent", attachment(torrent));
        site.set("/search/7654321", page("<a href='/torrent/other/download/2/b.torrent'>other</a>"));
        site.set("/search/2222222", page("<a href='/torrent/2222222/download/3/c.torrent'>c</a>"));
        site.set("/torrent/2222222/download/3/c.torrent", page("Access denied"));
        site.set("/search/3333333", page("denied", 403));
        site.set("/search/4444444", page("<a href='/torrent/fc2-ppv-4444444/download/4/d.torrent'>d</a>"
                                         "<a href='/torrent/fc2-ppv-4444444_2/download/5/e.torrent'>e</a>"));
        site.set("/torrent/fc2-ppv-4444444/download/4/d.torrent", attachment(torrent));
        site.set("/torrent/fc2-ppv-4444444_2/download/5/e.torrent", attachment(torrent));

        QTemporaryDir folder;
        QTemporaryDir logs;
        QVERIFY(folder.isValid() && logs.isValid());
        QNetworkAccessManager network;
        OneJavDownloader downloader(network, nullptr, site.url("/", "localhost"));
        downloader.setLogDirectory(logs.path());
        downloader.setRetryPolicy(1, 0);
        OffscreenLoader loader;
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QVector<VideoResult> results(1);
        for (const char *number : {"1234567", "7654321", "2222222", "3333333", "4444444"})
        {
            NumberCandidate candidate;
            candidate.code = QString::fromLatin1(number);
            results[0].candidates << candidate;
        }
        QString error;
        QVERIFY2(downloader.start(results, folder.path(), error, nullptr, &loader), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 90000);
        QVERIFY2(finished.first().at(0).toInt() == 2,
                 qPrintable(finished.first().at(4).toStringList().join('\n')));
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 2);
        QCOMPARE(site.hits.value("/torrent/2222222/download/3/c.torrent"), 2); // one retry
        QCOMPARE(site.hits.value("/search/3333333"), 1);
        QCOMPARE(QDir(folder.path()).entryList(QDir::Files),
                 QStringList({"a.torrent", "d.torrent", "e.torrent"}));
        QFile saved(folder.filePath("a.torrent"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), torrent);
        QVERIFY(!loader.window());
        QFile logFile(downloader.logPath());
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        const QString log = QString::fromUtf8(logFile.readAll());
        for (const auto &expected : {
                 QStringLiteral("방식 내장 브라우저"), QStringLiteral("접속 확인 통과"),
                 QStringLiteral("넘김: http://file.localhost"), QStringLiteral("다운로드 완료"),
                 QStringLiteral("1234567: 저장 완료"), QStringLiteral("작업 완료"),
                 QStringLiteral("4444444: 저장 완료: 파일 2개"),
                 QStringLiteral("실패 분류: 사이트 차단 1건, 다운로드 실패 1건")})
            QVERIFY2(log.contains(expected), qPrintable(expected + '\n' + log));
    }

    void stopsABatchWhileThePageIsStillLoading()
    {
        Site site;
        Site::Answer answer;
        answer.silent = true;
        site.set("/search/1234567", answer);
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QNetworkAccessManager network;
        OneJavDownloader downloader(network, nullptr, site.url("/"));
        OffscreenLoader loader;
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        NumberCandidate candidate;
        candidate.code = QStringLiteral("1234567");
        QVector<VideoResult> results(1);
        results[0].candidates << candidate;
        QString error;
        QVERIFY2(downloader.start(results, folder.path(), error, nullptr, &loader), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(site.hits.value("/search/1234567"), 1, 15000);
        loader.window()->close(); // the user closes the browser window
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QVERIFY(!downloader.busy());
        QVERIFY(!loader.window());
    }

    void leavesNoDownloadFoldersBehind()
    {
        QTRY_COMPARE_WITH_TIMEOUT(downloadFolders(), m_folders, 10000);
    }

    // By hand: the user passes the real site's check; nothing is bypassed.
    //   ONEJAV_CHECK_NUMBERS=<number>,<number>,<number>  WebEngineTests realSiteConnectionCheck
    void realSiteConnectionCheck()
    {
        const QStringList numbers = qEnvironmentVariable("ONEJAV_CHECK_NUMBERS").split(u',', Qt::SkipEmptyParts);
        if (numbers.size() < 3)
            QSKIP("Set ONEJAV_CHECK_NUMBERS to three numbers to check the real site by hand.");

        RunLog log;
        QVERIFY(log.open(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                         + QStringLiteral("/logs")));
        log.write(QStringLiteral("접속 확인 시험 시작: 앱 1.2, Qt %1, 품번 %2개")
                      .arg(QString::fromLatin1(qVersion())).arg(numbers.size()));
        WebEngineLoader loader;
        connect(&loader, &PageLoader::logLine, &loader, [&log](const QString &line) { log.write(line); });
        bool stopped = false;
        connect(&loader, &PageLoader::stopRequested, &loader, [&stopped]() { stopped = true; });
        constexpr int userTimeout = 10 * 60 * 1000;

        int opened = 0;
        QUrl file;
        QString reason;
        for (int i = 0; i < numbers.size() && !stopped; ++i)
        {
            const QString number = numbers.at(i);
            const QUrl search(QStringLiteral("https://onejav.com/search/") + number);
            loader.setStatus(QStringLiteral("접속 확인 시험 %1/%2 · %3 — 사람 확인 화면이 나오면 직접 통과해 주세요.")
                                 .arg(i + 1).arg(numbers.size()).arg(number));
            if (i > 0)
                QTest::qWait(2000);
            const auto result = waitFor(loader, [&]() { loader.loadPage(search); }, userTimeout, &stopped);
            if (!result)
            {
                reason = stopped ? QStringLiteral("사용자가 중단") : QStringLiteral("10분 안에 끝나지 않음");
                break;
            }
            if (result->failure != Failure::None)
            {
                reason = result->error;
                if (result->stopBatch)
                    break;
                continue;
            }
            ++opened;
            int all = 0;
            int matched = 0;
            const QUrl link = matchingLink(result->url, result->body, number, &all, &matched);
            log.write(QStringLiteral("[%1] 검색 결과: 다운로드 링크 %2개, 품번 일치 %3개").arg(number).arg(all).arg(matched));
            if (file.isEmpty())
                file = link;
        }

        bool saved = false;
        if (!stopped && !file.isEmpty())
        {
            loader.setStatus(QStringLiteral("접속 확인 시험: 파일 1개 받는 중"));
            QTest::qWait(2000);
            const auto result = waitFor(loader, [&]() { loader.loadFile(file); }, userTimeout, &stopped);
            if (result && result->failure == Failure::None)
            {
                const QByteArray &body = result->body;
                saved = body.startsWith('d') && body.endsWith('e') && body.contains("4:infod");
                QTemporaryDir folder;
                QFile out(folder.filePath(QStringLiteral("check.torrent")));
                saved = saved && out.open(QIODevice::WriteOnly) && out.write(body) == body.size();
                log.write(QStringLiteral("파일 1건: %1 bytes, .torrent 형식 %2 (시험용이라 저장 후 지움)")
                              .arg(body.size()).arg(saved ? QStringLiteral("맞음") : QStringLiteral("아님")));
                if (!saved)
                    reason = QStringLiteral("받은 내용이 .torrent가 아님");
            }
            else
                reason = result ? result->error : QStringLiteral("파일 요청이 끝나지 않음");
        }
        else if (reason.isEmpty())
            reason = QStringLiteral("받을 수 있는 일치 링크가 없음");

        const bool passed = opened == numbers.size() && saved;
        log.write(QStringLiteral("판정: %1 — 검색 페이지 %2/%3건 열림, 파일 %4건 저장%5")
                      .arg(passed ? QStringLiteral("통과") : QStringLiteral("실패"))
                      .arg(opened).arg(numbers.size()).arg(saved ? 1 : 0)
                      .arg(passed ? QString() : QStringLiteral(" (%1)").arg(reason)));
        loader.close();
        QVERIFY2(passed, qPrintable(log.path()));
    }

private:
    QStringList m_folders;
};

QTEST_MAIN(WebEngineTests)
#include "WebEngineTests.moc"
