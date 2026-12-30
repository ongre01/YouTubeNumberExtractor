#include "VideoUrlParser.h"
#include "CommentAnalyzer.h"
#include "AppSettings.h"
#include "OneJavDownloader.h"

#ifdef Q_OS_WIN
#include "ChromeDnsClient.h"
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#endif

#include <QBuffer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QTemporaryDir>

#include <QtTest>

namespace
{
VideoResult fromComment(const QString &text)
{
    VideoResult result;
    result.candidates = CommentAnalyzer::extract(text, "uploader", "comment", true);
    result.fetched = true;
    return result;
}

class TestReply : public QNetworkReply
{
public:
    TestReply(const QNetworkRequest &request, int status, const QByteArray &body, QObject *parent)
        : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        m_body.setData(body);
        m_body.open(QIODevice::ReadOnly);
        setOpenMode(QIODevice::ReadOnly | QIODevice::Unbuffered);
        QTimer::singleShot(0, this, [this]()
        {
            if (isFinished())
                return;
            emit readyRead();
            if (!isFinished())
            {
                setFinished(true);
                emit finished();
            }
        });
    }

    void abort() override
    {
        setError(OperationCanceledError, "aborted");
        setFinished(true);
        emit finished();
    }

    qint64 bytesAvailable() const override
    {
        return m_body.bytesAvailable() + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char *buffer, qint64 size) override { return m_body.read(buffer, size); }

private:
    QBuffer m_body;
};

class TestNetwork : public QNetworkAccessManager
{
public:
    struct Response
    {
        int status;
        QByteArray body;
    };
    QHash<QUrl, Response> responses;
    QList<QUrl> requests;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
    {
        requests.append(request.url());
        const auto response = responses.value(request.url(), {404, {}});
        return new TestReply(request, response.status, response.body, this);
    }
};
}

class CoreTests : public QObject
{
    Q_OBJECT

private slots:
    void parsesSupportedUrls()
    {
        QCOMPARE(VideoUrlParser::extractId("https://www.youtube.com/watch?v=xXRHJXM92iQ&t=3"),
                 QString("xXRHJXM92iQ"));
        QCOMPARE(VideoUrlParser::extractId("https://youtu.be/HPglbz8Yrc8"),
                 QString("HPglbz8Yrc8"));
        QCOMPARE(VideoUrlParser::extractId("https://www.youtube.com/shorts/69LxKF9k8EU"),
                 QString("69LxKF9k8EU"));
        QCOMPARE(VideoUrlParser::extractId("https://m.youtube.com/live/OPzP5zcmNR4"),
                 QString("OPzP5zcmNR4"));
        QCOMPARE(VideoUrlParser::extractId("7XlCdh_HPvk"),
                 QString("7XlCdh_HPvk"));
        QVERIFY(VideoUrlParser::extractId("https://youtube.com.evil.org/watch?v=xXRHJXM92iQ").isEmpty());
        QVERIFY(VideoUrlParser::extractId("https://example.com/watch?v=xXRHJXM92iQ").isEmpty());
        QVERIFY(VideoUrlParser::extractId("https://youtube.com/watch?v=short").isEmpty());
    }

    void extractsPaddedNumbersAndSuffix()
    {
        const auto found = CommentAnalyzer::extract(
            QStringLiteral("4845618_\n53720107\n예스파일 안내"), "uploader", "comment1", true);
        QCOMPARE(found.size(), 2);
        QCOMPARE(found[0].code, QString("4845618_"));
        QCOMPARE(found[1].code, QString("53720107"));
        QVERIFY(found[0].isChannelOwner);
        QVERIFY(found[0].isStandalone);
    }

    void ignoresUrlsAndLongNumericTokens()
    {
        const auto found = CommentAnalyzer::extract(
            QStringLiteral("https://a.example/?id=4802496\nabc4671205\n123456789\n4901244"),
            "commenter", "comment2", false);
        QCOMPARE(found.size(), 1);
        QCOMPARE(found[0].code, QString("4901244"));
        QVERIFY(!found[0].isChannelOwner);
    }

    void settingsRoundTrip()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString path = temp.filePath(QStringLiteral("example.ini"));
        AppSettingsData input;
        input.youtubeUrls = QStringLiteral("https://youtu.be/HPglbz8Yrc8\nhttps://youtu.be/xXRHJXM92iQ");
        input.apiKey = QStringLiteral("AIzaAnExampleKeyNotForRealUse1234567890123");
        input.commentPages = 12;
        {
            QSettings settings(path, QSettings::IniFormat);
            QString error;
#ifdef Q_OS_WIN
            QVERIFY2(AppSettings::save(settings, input, &error), qPrintable(error));
            QVERIFY(!settings.value(QStringLiteral("security/apiKeyDpapi")).toString().contains(input.apiKey));
#else
            QVERIFY(!AppSettings::save(settings, input, &error));
            QVERIFY(error.contains(QStringLiteral("API 키")));
#endif
        }
        {
            QSettings settings(path, QSettings::IniFormat);
            const auto output = AppSettings::load(settings);
            QCOMPARE(output.youtubeUrls, input.youtubeUrls);
            QCOMPARE(output.commentPages, 12);
#ifdef Q_OS_WIN
            QCOMPARE(output.apiKey, input.apiKey);
#else
            QVERIFY(output.apiKey.isEmpty());
#endif
        }
    }

    void preservesEmptyUrlListAndClampsPageCount()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings settings(temp.filePath(QStringLiteral("empty.ini")), QSettings::IniFormat);
        AppSettingsData input;
        input.youtubeUrls = QString();
        input.commentPages = 99;
        QString error;
        QVERIFY2(AppSettings::save(settings, input, &error), qPrintable(error));
        QVERIFY(settings.contains(QStringLiteral("input/youtubeUrls")));
        const auto output = AppSettings::load(settings);
        QCOMPARE(output.youtubeUrls, QString());
        QCOMPARE(output.commentPages, 20);
        QCOMPARE(output.apiKey, QString());
    }

    void deDuplicatesWithinComment()
    {
        const auto found = CommentAnalyzer::extract("4802496\n4802496", "uploader", "c", true);
        QCOMPARE(found.size(), 1);
    }

    void downloadsAllUniqueCandidates()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile existing(temp.filePath("87654321.torrent"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("original"), 8);
        existing.close();

        TestNetwork network;
        const QUrl search("https://onejav.com/search/0012345");
        const QUrl download("https://onejav.com/torrent/fc2ppv0012345/download/42/test.torrent");
        network.responses[search] = {200,
            "<a href='/torrent/fc2ppv00123456/download/1/longer.torrent'>longer</a>"
            "<a href='/torrent/other/download/0012345/0012345.torrent'>wrong ID</a>"
            "<a href='https://onejav.com.example/torrent/0012345/download/2/other.torrent'>offsite</a>"
            "<a class='button' href=\"/torrent/fc2ppv0012345/download/42/test.torrent\">download</a>"
            "<a href='https://onejav.com/torrent/fc2ppv0012345/download/42/test.torrent'>duplicate</a>"};
        const QByteArray torrent = QByteArray("d4:infod6:lengthi1e4:name1:x12:piece lengthi16384e6:pieces20:")
                                   + QByteArray(20, '\0') + "ee";
        network.responses[download] = {200, torrent};
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        const VideoResult noCandidates = fromComment("no numbers");
        QString error;
        QVERIFY(!downloader.start({noCandidates}, temp.path(), error));
        QVERIFY(!error.isEmpty());
        QVERIFY2(downloader.start({noCandidates, fromComment("87654321\n0012345_"),
                                   fromComment("87654321\n0012345")}, temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 6000);
        QCOMPARE(network.requests, QList<QUrl>({search, download}));
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QFile saved(temp.filePath("0012345.torrent"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), torrent);
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("original"));
    }

    void selectsAcrossPagesAndRejectsInvalidDownloads()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        const QUrl first("https://onejav.com/search/12345678");
        const QUrl second("https://onejav.com/search/12345678?page=2");
        const QUrl chosen("https://onejav.com/torrent/fc2-ppv-12345678/download/2/b.torrent");
        const QUrl next("https://onejav.com/search/7654321");
        network.responses[first] = {200,
            "<a href='/torrent/12345678/download/1/a.torrent'>a</a>"
            "<a href='?page=2'>next</a>"};
        network.responses[second] = {200, "<a href='/torrent/fc2-ppv-12345678/download/2/b.torrent'>b</a>"};
        network.responses[chosen] = {200, "<html>Access denied</html>"};
        network.responses[next] = {200, "<a href='/torrent/17654321/download/3/c.torrent'>not exact</a>"};

        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        connect(&downloader, &OneJavDownloader::selectionRequired, this,
                [&downloader](const QString &number, const QStringList &choices)
        {
            QCOMPARE(number, QString("12345678"));
            QCOMPARE(choices.size(), 2);
            downloader.choose(1);
        });
        QString error;
        QVERIFY2(downloader.start({fromComment("12345678\n7654321")}, temp.path(), error),
                 qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
        QCOMPARE(network.requests, QList<QUrl>({first, second, chosen, next}));
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QVERIFY(QDir(temp.path()).isEmpty());
    }

    void rejectsTruncatedMetadataAndStopsAtRateLimit()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        const QUrl first("https://onejav.com/search/1234567");
        const QUrl download("https://onejav.com/torrent/1234567/download/1/test.torrent");
        const QUrl limited("https://onejav.com/search/2222222");
        network.responses[first] = {200, "<a href='/torrent/1234567/download/1/test.torrent'>a</a>"};
        network.responses[download] = {200, "d4:infod4:name1:x12:piece lengthi1e6:pieces20:shortee"};
        network.responses[limited] = {429, {}};
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY2(downloader.start({fromComment("1234567"), fromComment("2222222\n3333333")},
                                  temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 8000);
        QCOMPARE(network.requests, QList<QUrl>({first, download, limited}));
        QCOMPARE(finished.first().at(2).toInt(), 2);
        QVERIFY(finished.first().at(3).toBool());
        QVERIFY(QDir(temp.path()).isEmpty());
    }

    void cancelsOneJavBatchDuringRequest()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        connect(&downloader, &OneJavDownloader::progress, &downloader, &OneJavDownloader::cancel);
        QString error;
        QVERIFY2(downloader.start({fromComment("1234567"), fromComment("9876543")}, temp.path(), error),
                 qPrintable(error));
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QVERIFY(!downloader.busy());
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(QDir(temp.path()).isEmpty());
    }

    void stopsOneJavBatchOnAccessDenied()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        const QUrl first("https://onejav.com/search/1234567");
        network.responses[first] = {403, "<html>Forbidden</html>"};
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY2(downloader.start({fromComment("1234567\n7654321")}, temp.path(), error),
                 qPrintable(error));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(network.requests, QList<QUrl>{first});
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QVERIFY(finished.first().at(4).toStringList().first().contains("HTTP 403"));
        QVERIFY(QDir(temp.path()).isEmpty());
    }

#ifdef Q_OS_WIN
    void chromeDnsDetectsFreshUserInstallWithoutDirectFallback()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto roots = {"ProgramW6432", "ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"};
        const auto original = QProcessEnvironment::systemEnvironment();
        const auto restore = qScopeGuard([&]()
        {
            for (const char *name : roots)
            {
                if (original.contains(name))
                    qputenv(name, original.value(name).toLocal8Bit());
                else
                    qunsetenv(name);
            }
        });
        for (const char *name : roots)
            QVERIFY(qputenv(name, QDir::toNativeSeparators(temp.filePath(name)).toLocal8Bit()));

        TestNetwork network;
        OneJavDownloader downloader(network);
        const auto connection = OneJavDownloader::Connection::ChromeDns;
        QString error;
        QVERIFY(!downloader.start({fromComment("1234567")}, temp.path(), error, connection));
        QVERIFY(error.contains("Chrome"));
        QVERIFY(!downloader.busy());
        QVERIFY(network.requests.isEmpty());

        QFile chrome(temp.filePath("LOCALAPPDATA/Google/Chrome/Application/chrome.exe"));
        QVERIFY(QDir().mkpath(QFileInfo(chrome).absolutePath()));
        QVERIFY(chrome.open(QIODevice::WriteOnly));
        chrome.close();
        QCOMPARE(ChromeDnsClient::findExecutable(), chrome.fileName());
        QVERIFY2(downloader.start({fromComment("1234567")}, temp.path(), error, connection),
                 qPrintable(error));
        downloader.cancel();
        QVERIFY(network.requests.isEmpty());
    }

    void cancelsBeforeOpeningChromeWithoutDirectRequests()
    {
        if (ChromeDnsClient::findExecutable().isEmpty())
            QSKIP("Google Chrome is not installed");
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        connect(&downloader, &OneJavDownloader::progress, &downloader, &OneJavDownloader::cancel);
        QString error;
        QVERIFY2(downloader.start({fromComment("1234567")}, temp.path(), error,
                                  OneJavDownloader::Connection::ChromeDns),
                 qPrintable(error));
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QVERIFY(network.requests.isEmpty());
    }

    void chromeDnsSavesBatchAfterConfirmation()
    {
        if (ChromeDnsClient::findExecutable().isEmpty())
            QSKIP("Google Chrome is not installed");

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QUrl site(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        const QByteArray first = "/torrent/fc2ppv0012345/download/1/a.torrent";
        const QByteArray second = "/torrent/2345678/download/2/b.torrent";
        const QByteArray binary = QByteArray("d4:infod6:lengthi57425920e4:name1:x12:piece lengthi16384e6:pieces70100:")
                                  + QByteArray(70000, '\xff') + QByteArray(100, '\0') + "ee";
        QList<QByteArray> requests;
        connect(&server, &QTcpServer::newConnection, &server, [&]()
        {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket]()
            {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                    return;
                const auto path = socket->readAll().split(' ').value(1);
                if (path != "/favicon.ico")
                    requests.append(path);
                QByteArray headers, body;
                if (path == "/")
                {
                    headers = "200 OK\r\nContent-Type: text/html";
                    body = "<title>Qt Test</title><link rel='icon' href='data:,'>";
                }
                else if (path == "/search/0012345")
                    headers = "302 Found\r\nLocation: /results";
                else if (path == "/results" || path == "/search/2345678")
                {
                    headers = "200 OK\r\nContent-Type: text/html";
                    body = "<a href='" + (path == "/results" ? first : second)
                           + "'>download</a><img src='/unexpected'>";
                }
                else if (path == first || path == second)
                {
                    headers = "200 OK\r\nContent-Type: application/x-bittorrent\r\n"
                              "Content-Disposition: attachment; filename=fixture.torrent";
                    body = binary;
                }
                else if (path == "/search/3456789")
                    headers = "302 Found\r\nLocation: https://example.invalid/blocked";
                else if (path == "/search/4567890")
                {
                    headers = "200 OK\r\nContent-Type: text/html";
                    body = QByteArray(8 * 1024 * 1024 + 1, 'x');
                }
                else
                    headers = "403 Forbidden";
                socket->write("HTTP/1.1 " + headers + "\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        OneJavDownloader downloader(network, nullptr, site);
        QSignalSpy ready(&downloader, &OneJavDownloader::chromeConfirmationRequired);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY2(downloader.start({fromComment("0012345_\n2345678\n3456789"),
                                   fromComment("0012345\n4567890\n5678901\n6789012")},
                                  temp.path(), error, OneJavDownloader::Connection::ChromeDns),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT((!ready.isEmpty() && !requests.isEmpty()) || !finished.isEmpty(), 22000);
        if (!finished.isEmpty())
            QFAIL(qPrintable(finished.first().at(4).toStringList().join('\n')));
        QCOMPARE(requests, QList<QByteArray>{"/"});
        downloader.confirmChrome();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 40000);
        QVERIFY(network.requests.isEmpty());
        const auto details = finished.first().at(4).toStringList();
        QVERIFY2(finished.first().at(0).toInt() == 2, qPrintable(details.join('\n')));
        QCOMPARE(finished.first().at(2).toInt(), 3);
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(details.size(), 5);
        QVERIFY(details.at(2).contains(QStringLiteral("리디렉션")));
        QVERIFY(details.at(3).contains(QStringLiteral("크기")));
        QVERIFY(details.at(4).contains("HTTP 403"));
        QCOMPARE(requests, QList<QByteArray>({"/", "/search/0012345", "/results", first,
                                              "/search/2345678", second, "/search/3456789",
                                              "/search/4567890", "/search/5678901"}));
        for (const auto &name : {"0012345.torrent", "2345678.torrent"})
        {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), binary);
        }
    }
#endif
};

QTEST_GUILESS_MAIN(CoreTests)
#include "CoreTests.moc"
