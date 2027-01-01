#include "VideoUrlParser.h"
#include "CommentAnalyzer.h"
#include "AppSettings.h"
#include "ChromeWindow.h"
#include "OneJavDownloader.h"
#include "TorrentReport.h"

#include <QBuffer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <QtTest>
#include <functional>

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
    QHash<QUrl, QList<Response>> earlier; // given first, one for each request
    QList<QUrl> requests;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
    {
        requests.append(request.url());
        const QUrl url = request.url();
        const Response response = earlier.value(url).isEmpty() ? responses.value(url, {404, {}})
                                                               : earlier[url].takeFirst();
        return new TestReply(request, response.status, response.body, this);
    }
};

QByteArray torrentNamed(const QByteArray &name)
{
    return "d4:infod6:lengthi1e4:name" + QByteArray::number(name.size()) + ':' + name
        + "12:piece lengthi16384e6:pieces20:" + QByteArray(20, '\0') + "ee";
}

// Stands in for the user's Chrome: "downloads" are files the test drops into a folder.
class FakeChrome : public ChromeWindow
{
public:
    QTemporaryDir folder;
    QList<QUrl> opened;
    QList<qint64> openedAt;
    QElapsedTimer clock;
    QString openError;
    int closeCount = 0;
    std::function<void(const QUrl &)> onOpen;

    FakeChrome() { clock.start(); }

    bool open(const QUrl &url, QString &error) override
    {
        if (!openError.isEmpty())
        {
            error = openError;
            return false;
        }
        opened << url;
        openedAt << clock.elapsed();
        if (onOpen)
            QTimer::singleShot(100, this, [this, url]() { onOpen(url); });
        return true;
    }

    QString downloadDirectory() const override { return folder.path(); }
    QString version() const override { return QStringLiteral("0.0-test"); }
    void close() override { ++closeCount; }

    void drop(const QString &name, const QByteArray &data)
    {
        QFile file(folder.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }
};

// The real Chrome, moved off the screen and without background traffic.
class OffscreenChrome : public ChromeWindow
{
protected:
    QStringList extraArguments() const override
    {
        return {"--window-position=-32000,-32000", "--disable-background-networking",
                "--disable-component-update"};
    }
};

// Stands in for the built-in browser: answers come from a table, a moment later.
class FakeLoader : public PageLoader
{
public:
    QHash<QUrl, PageResult> answers;
    QHash<QUrl, QList<PageResult>> earlier; // given first, one for each request
    QList<QUrl> pages;
    QList<QUrl> files;
    QStringList statuses;
    bool silent = false; // never answers, like a page the user has to act on
    int closeCount = 0;
    std::function<void(const QUrl &)> onLoadFile;

    void answer(const QString &url, const QByteArray &body) { answers[QUrl(url)].body = body; }

    void answerFirst(const QString &url, const QByteArray &body)
    {
        PageResult result;
        result.body = body;
        earlier[QUrl(url)] << result;
    }

    void refuseFirst(const QString &url, Failure failure, const QString &error)
    {
        PageResult result;
        result.failure = failure;
        result.error = error;
        earlier[QUrl(url)] << result;
    }

    void refuse(const QString &url, Failure failure, const QString &error, bool stopBatch = false)
    {
        PageResult &result = answers[QUrl(url)];
        result.failure = failure;
        result.error = error;
        result.stopBatch = stopBatch;
    }

    void loadPage(const QUrl &url) override
    {
        pages << url;
        reply(url);
    }

    void loadFile(const QUrl &url) override
    {
        files << url;
        if (onLoadFile)
            onLoadFile(url);
        reply(url);
    }

    void setStatus(const QString &text) override { statuses << text; }
    void abort() override { ++m_generation; }

    void close() override
    {
        abort();
        ++closeCount;
    }

private:
    void reply(const QUrl &url)
    {
        emit logLine(QStringLiteral("이동: %1").arg(url.toString()));
        if (silent)
            return;
        PageResult result = answers.value(url);
        if (!earlier.value(url).isEmpty())
            result = earlier[url].takeFirst();
        else if (!answers.contains(url))
        {
            result.failure = Failure::PageFormat;
            result.error = QStringLiteral("요청 실패 (HTTP 404)");
        }
        result.url = url;
        QTimer::singleShot(0, this, [this, result, generation = m_generation]()
        {
            if (generation == m_generation)
                emit finished(result);
        });
    }

    int m_generation = 0;
};

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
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
        QFile existing(temp.filePath("test.torrent"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("original"), 8);
        existing.close();

        TestNetwork network;
        const QUrl none("https://onejav.com/search/87654321");
        const QUrl search("https://onejav.com/search/0012345");
        const QUrl download("https://onejav.com/torrent/fc2ppv0012345/download/42/test.torrent");
        network.responses[none] = {200, "<a href='/torrent/17654321/download/3/c.torrent'>not exact</a>"};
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
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 8000);
        QCOMPARE(network.requests, QList<QUrl>({none, search, download}));
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QFile saved(temp.filePath("test_(2).torrent"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), torrent);
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("original"));
    }

    void savesEveryFileOfANumberAcrossPages()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        const QUrl first("https://onejav.com/search/12345678");
        const QUrl second("https://onejav.com/search/12345678?page=2");
        const QUrl one("https://onejav.com/torrent/12345678/download/1/a.torrent");
        const QUrl two("https://onejav.com/torrent/fc2-ppv-12345678/download/2/b.torrent");
        const QUrl next("https://onejav.com/search/7654321");
        network.responses[first] = {200,
            "<a href='/torrent/12345678/download/1/a.torrent'>a</a>"
            "<a href='?page=2'>next</a>"};
        network.responses[second] = {200, "<a href='/torrent/fc2-ppv-12345678/download/2/b.torrent'>b</a>"};
        network.responses[one] = {200, torrentNamed("a")};
        network.responses[two] = {200, "<html>Access denied</html>"};
        network.responses[next] = {200, "<a href='/torrent/17654321/download/3/c.torrent'>not exact</a>"};

        OneJavDownloader downloader(network);
        downloader.setRetryPolicy(0, 0);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        const QVector<VideoResult> videos{fromComment("12345678\n7654321")};
        QString error;
        QVERIFY2(downloader.start(videos, temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
        QCOMPARE(network.requests, QList<QUrl>({first, second, one, two, next}));
        QCOMPARE(finished.first().at(0).toInt(), 0); // a file of the number is missing
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList{"a.torrent"});
        auto numbers = downloader.numberResults();
        QCOMPARE(numbers.size(), 2);
        QCOMPARE(numbers.at(0).number, QString("12345678"));
        QVERIFY(numbers.at(0).status == NumberResult::Status::Failed);
        QCOMPARE(numbers.at(0).files, 1);
        QCOMPARE(numbers.at(0).expected, 2);
        QVERIFY(numbers.at(1).status == NumberResult::Status::NoLink);

        // The next batch takes every file again and leaves the earlier one alone.
        network.responses[one] = {200, torrentNamed("a again")};
        network.responses[two] = {200, torrentNamed("b")};
        network.requests.clear();
        QVERIFY2(downloader.start(videos, temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 15000);
        QCOMPARE(network.requests, QList<QUrl>({first, second, one, two, next}));
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files),
                 QStringList({"a.torrent", "a_(2).torrent", "b.torrent"}));
        QCOMPARE(readFile(temp.filePath("a.torrent")), torrentNamed("a"));
        QCOMPARE(readFile(temp.filePath("a_(2).torrent")), torrentNamed("a again"));
        QCOMPARE(readFile(temp.filePath("b.torrent")), torrentNamed("b"));
        numbers = downloader.numberResults();
        QCOMPARE(numbers.size(), 2);
        QVERIFY(numbers.at(0).status == NumberResult::Status::Saved);
        QCOMPARE(numbers.at(0).files, 2);
    }

    void savesEachFileOnceAlthoughItsDownloadIdChanges()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        const QUrl search("https://onejav.com/search/3116506");
        const QUrl base("https://onejav.com/torrent/fc2-ppv-3116506/download/111/a.torrent");
        const QUrl extra("https://onejav.com/torrent/fc2-ppv-3116506_2/download/222/b.torrent");
        // The page lists them the other way round: the numbering follows the post names.
        network.responses[search] = {200,
            "<a href='/torrent/fc2-ppv-3116506_2/download/222/b.torrent'>b</a>"
            "<a href='/torrent/fc2-ppv-3116506/download/111/a.torrent'>a</a>"
            "<a href='/torrent/FC2-PPV-3116506/download/333/a.torrent'>a again</a>"};
        network.responses[base] = {200, torrentNamed("a")};
        network.responses[extra] = {200, torrentNamed("b")};
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY2(downloader.start({fromComment("3116506")}, temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
        QCOMPARE(network.requests, QList<QUrl>({search, base, extra}));
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList({"a.torrent", "b.torrent"}));
        QCOMPARE(readFile(temp.filePath("a.torrent")), torrentNamed("a"));
        QCOMPARE(readFile(temp.filePath("b.torrent")), torrentNamed("b"));

        // Both files being there does not stop another batch from taking them.
        network.requests.clear();
        QVERIFY2(downloader.start({fromComment("3116506")}, temp.path(), error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 10000);
        QCOMPARE(network.requests, QList<QUrl>({search, base, extra}));
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files),
                 QStringList({"a.torrent", "a_(2).torrent", "b.torrent", "b_(2).torrent"}));
        QCOMPARE(finished.at(1).at(0).toInt(), 1);
        QVERIFY(downloader.numberResults().at(0).status == NumberResult::Status::Saved);
        QCOMPARE(downloader.numberResults().at(0).files, 2);
    }

    void countsTheFilesReceivedBeforeAStop_data()
    {
        QTest::addColumn<QString>("how");
        QTest::newRow("rate limit") << QStringLiteral("limit");
        QTest::newRow("stop button") << QStringLiteral("stop");
        QTest::newRow("skip button") << QStringLiteral("skip");
    }

    void countsTheFilesReceivedBeforeAStop()
    {
        QFETCH(QString, how);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString one = "https://onejav.com/torrent/1111111/download/1/a.torrent";
        const QString two = "https://onejav.com/torrent/1111111_2/download/2/b.torrent";
        FakeLoader loader;
        loader.answer("https://onejav.com/search/1111111",
                      "<a href='/torrent/1111111/download/1/a.torrent'>a</a>"
                      "<a href='/torrent/1111111_2/download/2/b.torrent'>b</a>");
        loader.answer(one, torrentNamed("1111111"));
        loader.answer(two, torrentNamed("1111111"));
        loader.answer("https://onejav.com/search/2222222", "<a href='/none'>none</a>");
        if (how == "limit")
            loader.refuse(two, Failure::RateLimit, "HTTP 429", true);
        loader.onLoadFile = [&](const QUrl &url)
        {
            if (url != QUrl(two) || how == "limit")
                return;
            loader.silent = true; // the second file is still on its way
            QTimer::singleShot(0, &loader, [&]()
            {
                loader.silent = false;
                if (how == "skip")
                    emit loader.skipRequested();
                else
                    emit loader.stopRequested();
            });
        };
        TestNetwork network;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222")}, temp.path(), error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);

        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList{"a.torrent"});
        const auto numbers = downloader.numberResults();
        QCOMPARE(numbers.size(), 2);
        QCOMPARE(numbers.at(0).files, 1);
        QCOMPARE(numbers.at(0).expected, 2);
        using Status = NumberResult::Status;
        const Status current = how == "limit" ? Status::Failed
            : how == "skip" ? Status::Skipped : Status::NotRun;
        QVERIFY(numbers.at(0).status == current);
        QCOMPARE(numbers.at(1).number, QString("2222222"));
        QVERIFY(numbers.at(1).status == (how == "skip" ? Status::NoLink : Status::NotRun));
        QCOMPARE(finished.first().at(3).toBool(), how != "skip");
    }

    void sortsUrlsIntoReceivedPartialAndFailed()
    {
        using Status = NumberResult::Status;
        const auto number = [](const QString &code, Status status, int files, int expected = 0,
                               const QString &error = QString())
        {
            NumberResult result;
            result.number = code;
            result.status = status;
            result.files = files;
            result.expected = expected;
            result.error = error;
            return result;
        };
        const auto video = [](const QString &id, const QString &comment)
        {
            VideoResult result = fromComment(comment);
            result.videoId = id;
            result.input = "https://youtu.be/" + id;
            result.title = id;
            return result;
        };
        QVector<VideoResult> videos{
            video("aaaaaaaaaaa", "1000001"),
            video("bbbbbbbbbbb", "1000002\n1000001_\n1000001"),
            video("ccccccccccc", "1000001\n1000003"),
            video("ddddddddddd", "1000003"),
            video("eeeeeeeeeee", "no numbers"),
            video("fffffffffff", "1000004"),
            video("ggggggggggg", "1000005"),
        };
        VideoResult broken = video("hhhhhhhhhhh", "1000001"); // a later comment page failed
        broken.error = "quota";
        videos << broken;
        VideoResult invalid;
        invalid.input = "not a url";
        invalid.error = "bad address";
        videos << invalid;

        const auto report = TorrentReport::build(videos, {
            number("1000001", Status::Saved, 1), number("1000002", Status::Saved, 1),
            number("1000003", Status::NoLink, 0), number("1000004", Status::Failed, 1, 2, "denied"),
            number("1000005", Status::NotRun, 0)});

        const auto keys = [](const QVector<TorrentReport::Entry> &entries)
        {
            QStringList result;
            for (const auto &entry : entries)
                result << entry.key;
            return result;
        };
        QCOMPARE(keys(report.received), QStringList({"aaaaaaaaaaa", "bbbbbbbbbbb"}));
        // In each list the ones that another batch can help with come first.
        QCOMPARE(keys(report.partial), QStringList({"fffffffffff", "hhhhhhhhhhh", "ccccccccccc"}));
        QCOMPARE(keys(report.failed), QStringList({"ggggggggggg", "not a url", "ddddddddddd", "eeeeeeeeeee"}));
        QCOMPARE(report.received.size() + report.partial.size() + report.failed.size(), videos.size());
        QCOMPARE(report.received.at(1).notes,
                 QStringList({QStringLiteral("1000002: 저장"), QStringLiteral("1000001: 저장")}));
        QCOMPARE(report.partial.first().notes,
                 QStringList{QStringLiteral("1000004: 실패 - denied (파일 2개 중 1개 받음)")});
        QCOMPARE(report.partial.at(1).notes,
                 QStringList({QStringLiteral("오류: quota"), QStringLiteral("1000001: 저장")}));
        QCOMPARE(report.failed.at(0).notes, QStringList{QStringLiteral("1000005: 중단되어 처리하지 못함")});
        QCOMPARE(report.failed.at(2).notes, QStringList{QStringLiteral("1000003: 링크 없음")});
        QCOMPARE(report.failed.at(3).notes, QStringList{QStringLiteral("품번 후보 없음")});
    }

    void removesOnlyTheLinesOfTheChosenUrls()
    {
        const QString box = "https://www.youtube.com/watch?v=aaaaaaaaaaa&t=3\n"
                            "\n"
                            "https://youtu.be/bbbbbbbbbbb\n"
                            "  not a url \n"
                            "https://www.youtube.com/shorts/aaaaaaaaaaa\n"
                            "ccccccccccc\n"
                            "https://youtu.be/ddddddddddd";
        QCOMPARE(TorrentReport::withoutLines(box, {"aaaaaaaaaaa", "ccccccccccc"}),
                 QString("\nhttps://youtu.be/bbbbbbbbbbb\n  not a url \nhttps://youtu.be/ddddddddddd"));
        QCOMPARE(TorrentReport::withoutLines(box, {TorrentReport::lineKey("not a url")}),
                 QString(box).remove("  not a url \n"));
        QCOMPARE(TorrentReport::withoutLines(box, {}), box);
    }

    void numbersATakenNameAndKeepsEveryFileInTheFolder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath("downloads");
        const QString search = "https://onejav.com/search/";
        const QString torrent = "https://onejav.com/torrent/";
        // Two numbers whose files have one name, and a name that points out of the folder.
        const QString first = "1111111/download/1/a%252.torrent";
        const QString second = "2222222/download/2/a%252.torrent";
        const QString outside = "3333333/download/3/..%5C..%5Cx%3Ay.torrent";
        FakeLoader loader;
        loader.answer(search + "1111111", "<a href='/torrent/" + first.toLatin1() + "'>a</a>");
        loader.answer(search + "2222222", "<a href='/torrent/" + second.toLatin1() + "'>a</a>");
        loader.answer(search + "3333333", "<a href='/torrent/" + outside.toLatin1() + "'>x</a>");
        loader.answer(torrent + first, torrentNamed("first"));
        loader.answer(torrent + second, torrentNamed("second"));
        loader.answer(torrent + outside, torrentNamed("third"));
        TestNetwork network;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222\n3333333")}, folder, error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);
        QCOMPARE(finished.first().at(0).toInt(), 3);
        // QDir::Hidden: a name that starts with a dot is hidden outside Windows.
        QCOMPARE(QDir(folder).entryList(QDir::Files | QDir::Hidden),
                 QStringList({".._.._x_y.torrent", "a%2.torrent", "a%2_(2).torrent"}));
        QVERIFY(QDir(temp.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
        QCOMPARE(readFile(folder + "/a%2.torrent"), torrentNamed("first"));
        QCOMPARE(readFile(folder + "/a%2_(2).torrent"), torrentNamed("second"));

        QVERIFY(downloader.start({fromComment("1111111")}, folder, error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 10000);
        QCOMPARE(readFile(folder + "/a%2_(3).torrent"), torrentNamed("first"));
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
        downloader.setRetryPolicy(0, 0);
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

    void semiAutomaticSavesDownloadsInOrder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile existing(temp.filePath("onejav.com_fc2ppv0012345.torrent"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("original"), 8);
        existing.close();

        TestNetwork network;
        FakeChrome chrome;
        const QByteArray first = torrentNamed("FC2-PPV-0012345");
        const QByteArray second = torrentNamed("no code here");
        chrome.onOpen = [&](const QUrl &url)
        {
            if (url.path().endsWith("0012345"))
            {
                // A download that is still running must not be taken.
                chrome.drop("unfinished.torrent.crdownload", "d4:info");
                chrome.drop("onejav.com_fc2ppv0012345.torrent", first);
            }
            else
                chrome.drop("download (1)", second);
        };
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QSignalSpy steps(&downloader, &OneJavDownloader::manualStep);
        QString error;
        QVERIFY2(downloader.start({fromComment("0012345_\n1234567")}, temp.path(), error, &chrome),
                 qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
        QCOMPARE(chrome.opened, QList<QUrl>({QUrl("https://onejav.com/search/0012345"),
                                             QUrl("https://onejav.com/search/1234567")}));
        QVERIFY(chrome.openedAt.at(1) - chrome.openedAt.at(0) >= 2000);
        QCOMPARE(steps.size(), 2);
        QCOMPARE(finished.first().at(0).toInt(), 2);
        QCOMPARE(finished.first().at(1).toInt(), 0);
        QCOMPARE(finished.first().at(2).toInt(), 0);
        QCOMPARE(readFile(temp.filePath("onejav.com_fc2ppv0012345_(2).torrent")), first);
        QCOMPARE(readFile(temp.filePath("download.torrent")), second);
        QCOMPARE(readFile(temp.filePath("onejav.com_fc2ppv0012345.torrent")), QByteArray("original"));
        QCOMPARE(chrome.closeCount, 1);
        QVERIFY(QFile::exists(chrome.folder.filePath("unfinished.torrent.crdownload")));
        QVERIFY(!QFile::exists(chrome.folder.filePath("download (1)")));
        QVERIFY(network.requests.isEmpty());
    }

    void semiAutomaticRejectsNonTorrentAndHoldsAnotherNumber()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        FakeChrome chrome;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QSignalSpy notices(&downloader, &OneJavDownloader::manualNotice);
        chrome.onOpen = [&](const QUrl &) { chrome.drop("page.torrent", "<html>Access denied</html>"); };
        QString error;
        QVERIFY(downloader.start({fromComment("1234567")}, temp.path(), error, &chrome));
        QTRY_COMPARE_WITH_TIMEOUT(notices.size(), 1, 5000);
        QCOMPARE(notices.at(0).at(1).toBool(), false);
        QVERIFY(downloader.busy());

        const QByteArray other = torrentNamed("FC2-PPV-7654321");
        chrome.drop("other.torrent", other);
        QTRY_COMPARE_WITH_TIMEOUT(notices.size(), 2, 5000);
        QCOMPARE(notices.at(1).at(1).toBool(), true);
        QVERIFY(notices.at(1).at(0).toString().contains("7654321"));
        QVERIFY(QDir(temp.path()).isEmpty());
        QTest::qWait(1200); // A held file is not reported twice.
        QCOMPARE(notices.size(), 2);

        // Downloading it again gives Chrome's marked name.
        chrome.drop("other (1).torrent", other);
        QTRY_COMPARE_WITH_TIMEOUT(notices.size(), 3, 5000);
        downloader.acceptFile();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList{"other.torrent"});
        QCOMPARE(readFile(temp.filePath("other.torrent")), other);
    }

    void semiAutomaticSkipsReopensAndCancels()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        FakeChrome chrome;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1234567\n2222222\n3333333")}, temp.path(), error, &chrome));
        QTRY_COMPARE(chrome.opened.size(), 1);
        downloader.reopen();
        QCOMPARE(chrome.opened.size(), 2);
        QCOMPARE(chrome.opened.at(1), chrome.opened.at(0));
        downloader.skip();
        QTRY_COMPARE_WITH_TIMEOUT(chrome.opened.size(), 3, 5000);
        QCOMPARE(chrome.opened.at(2), QUrl("https://onejav.com/search/2222222"));
        downloader.cancel();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 0);
        QCOMPARE(chrome.closeCount, 1);
        QVERIFY(!downloader.busy());
        QTest::qWait(700); // Nothing runs after the batch ends.
        QCOMPARE(chrome.opened.size(), 3);
        QVERIFY(QDir(temp.path()).isEmpty());
    }

    void semiAutomaticStopsWhenChromeCannotOpen()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        FakeChrome chrome;
        chrome.openError = "no chrome";
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1234567\n2222222")}, temp.path(), error, &chrome));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(downloader.stopReason(), QString("no chrome"));
        QCOMPARE(chrome.closeCount, 1);
    }

    void writesJobLogWithoutUserFolderAndKeepsTwenty()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        for (int i = 0; i < 25; ++i)
        {
            QFile old(logs.filePath(QStringLiteral("onejav-20200101-0000%1-000.txt").arg(i, 2, 10, QChar('0'))));
            QVERIFY(old.open(QIODevice::WriteOnly));
        }
        TestNetwork network;
        FakeChrome chrome;
        chrome.onOpen = [&](const QUrl &) { chrome.drop("a.torrent", torrentNamed("1234567")); };
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1234567")}, temp.path(), error, &chrome));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QCOMPARE(QDir(logs.path()).entryList({"onejav-*.txt"}, QDir::Files).size(), 20);
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        for (const auto &expected : {QStringLiteral("작업 시작"), QStringLiteral("Chrome 반자동"),
                                     QStringLiteral("https://onejav.com/search/1234567"),
                                     QStringLiteral("파일 감지: a.torrent"), QStringLiteral("저장 완료"),
                                     QStringLiteral("Chrome 버전: 0.0-test"), QStringLiteral("작업 완료")})
            QVERIFY2(text.contains(expected), qPrintable(expected));
        QVERIFY(!text.contains(QDir::homePath(), Qt::CaseInsensitive));
        QVERIFY(!text.contains(QDir::toNativeSeparators(QDir::homePath()), Qt::CaseInsensitive));
        if (temp.path().startsWith(QDir::homePath(), Qt::CaseInsensitive))
            QVERIFY(text.contains("%USERPROFILE%"));
    }

    void realChromeSavesItsOwnDownloads()
    {
#ifndef Q_OS_WIN
        QSKIP("Windows only");
#endif
        if (ChromeWindow::findExecutable().isEmpty())
            QSKIP("Google Chrome is not installed");

        // Each search page starts its download by itself, as a click on the link would.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QList<QByteArray> paths;
        connect(&server, &QTcpServer::newConnection, &server, [&]()
        {
            while (QTcpSocket *socket = server.nextPendingConnection())
            {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket]()
                {
                    const QByteArray path = socket->readAll().split(' ').value(1);
                    const QByteArray number = path.split('/').value(2);
                    QByteArray status = "200 OK";
                    QByteArray headers = "Content-Type: text/html\r\n";
                    QByteArray body;
                    if (path.startsWith("/search/"))
                        body = "<a id='d' href='/torrent/" + number + "/download/1/onejav.com_fc2ppv" + number
                             + ".torrent'>Download</a><script>document.getElementById('d').click()</script>";
                    else if (path.startsWith("/torrent/"))
                    {
                        headers = "Content-Type: application/x-bittorrent\r\n"
                                  "Content-Disposition: attachment\r\n";
                        body = torrentNamed(number);
                    }
                    else
                        status = "404 Not Found";
                    paths << path;
                    socket->write("HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: "
                                  + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        TestNetwork network;
        OffscreenChrome chrome;
        OneJavDownloader downloader(network, nullptr,
                                    QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString profile;
        connect(&downloader, &OneJavDownloader::manualStep, this, [&]()
        {
            profile = QFileInfo(chrome.downloadDirectory()).path();
        });
        QString error;
        QVERIFY(downloader.start({fromComment("1234567\n7654321")}, temp.path(), error, &chrome));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 60000);
        QVERIFY2(finished.first().at(0).toInt() == 2,
                 qPrintable(finished.first().at(4).toStringList().join(" / ")));
        QCOMPARE(readFile(temp.filePath("onejav.com_fc2ppv1234567.torrent")), torrentNamed("1234567"));
        QCOMPARE(readFile(temp.filePath("onejav.com_fc2ppv7654321.torrent")), torrentNamed("7654321"));
        QVERIFY(paths.contains("/search/1234567") && paths.contains("/search/7654321"));
        QVERIFY(!profile.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(profile), 20000);
    }

    void builtInBrowserSavesWhatItReads()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        const QString one = "https://onejav.com/search/0012345";
        const QString none = "https://onejav.com/search/7654321";
        const QString two = "https://onejav.com/search/12345678";
        const QString file = "https://onejav.com/torrent/fc2ppv0012345/download/42/test.torrent";
        const QString chosen = "https://onejav.com/torrent/12345678/download/2/b.torrent";
        FakeLoader loader;
        loader.answer(one, "<a href='/torrent/fc2ppv0012345/download/42/test.torrent'>Download</a>");
        loader.answer(file, torrentNamed("0012345"));
        loader.answer(none, "<a href='/torrent/17654321/download/3/c.torrent'>not exact</a>");
        loader.answer(two, "<a href='/torrent/12345678/download/1/a.torrent'>a</a>"
                           "<a href='/torrent/12345678/download/2/b.torrent'>b</a>");
        loader.answer(chosen, torrentNamed("12345678"));
        const QString other = "https://onejav.com/torrent/12345678/download/1/a.torrent";
        loader.answer(other, torrentNamed("other"));
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY2(downloader.start({fromComment("0012345\n7654321\n12345678")}, temp.path(), error,
                                  nullptr, &loader), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);
        QCOMPARE(loader.pages, QList<QUrl>({QUrl(one), QUrl(none), QUrl(two)}));
        QCOMPARE(loader.files, QList<QUrl>({QUrl(file), QUrl(other), QUrl(chosen)}));
        QCOMPARE(finished.first().at(0).toInt(), 2);
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 0);
        QCOMPARE(readFile(temp.filePath("test.torrent")), torrentNamed("0012345"));
        QCOMPARE(readFile(temp.filePath("a.torrent")), torrentNamed("other"));
        QCOMPARE(readFile(temp.filePath("b.torrent")), torrentNamed("12345678"));
        QCOMPARE(loader.closeCount, 1);
        QCOMPARE(network.requests.size(), 0);
        QVERIFY(loader.statuses.join('\n').contains(QStringLiteral("OneJAV 2/3 · 7654321")));
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        for (const auto &expected : {QStringLiteral("방식 내장 브라우저"), QStringLiteral("이동: ") + one,
                                     QStringLiteral("[0012345] 검색 중 (1페이지)"),
                                     QStringLiteral("다운로드 링크 1개, 품번 일치 누적 1개"),
                                     QStringLiteral("일치하는 파일 2개를 모두 받음"),
                                     QStringLiteral("12345678: 저장 완료: 파일 2개"),
                                     QStringLiteral("작업 완료")})
            QVERIFY2(text.contains(expected), qPrintable(expected));
        QVERIFY(!text.contains(QStringLiteral("실패 분류")));
    }

    void builtInBrowserCountsWhyItemsFailed()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        const QString search = "https://onejav.com/search/";
        const QString torrent = "https://onejav.com/torrent/";
        FakeLoader loader;
        loader.refuse(search + "1111111", Failure::Connection,
                      QStringLiteral("연결 실패: net::ERR_CONNECTION_RESET"));
        loader.refuse(search + "2222222", Failure::Blocked, QStringLiteral("요청 실패 (HTTP 403)"));
        loader.answer(search + "3333333", "<a href='/torrent/3333333/download/1/a.torrent'>a</a>");
        loader.answer(torrent + "3333333/download/1/a.torrent", "<html>denied</html>");
        loader.answer(search + "4444444", "<html></html>");
        loader.answer(search + "5555555", "<a href='/torrent/5555555/download/1/a.torrent'>a</a>");
        loader.answer(torrent + "5555555/download/1/a.torrent", torrentNamed("5555555"));
        // The folder disappears while the last file is on its way.
        loader.onLoadFile = [&temp](const QUrl &url)
        {
            if (url.path().startsWith("/torrent/5555555"))
                QDir(temp.path()).removeRecursively();
        };
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setRetryPolicy(0, 0);
        downloader.setLogDirectory(logs.path());
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222\n3333333\n4444444\n5555555")},
                                 temp.path(), error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
        QCOMPARE(finished.first().at(2).toInt(), 5);
        QVERIFY(!finished.first().at(3).toBool());
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        for (const auto &expected : {
                 QStringLiteral("1111111: 연결 실패: net::ERR_CONNECTION_RESET [연결 실패]"),
                 QStringLiteral("2222222: 요청 실패 (HTTP 403) [사이트 차단]"),
                 QStringLiteral("3333333: 유효한 .torrent 응답이 아님 [다운로드 실패]"),
                 QStringLiteral("[페이지 형식 변경]"), QStringLiteral("[저장 실패]"),
                 QStringLiteral("실패 분류: 연결 실패 1건, 사이트 차단 1건, 페이지 형식 변경 1건, "
                                "다운로드 실패 1건, 저장 실패 1건")})
            QVERIFY2(text.contains(expected), qPrintable(expected + '\n' + text));
    }

    void builtInBrowserStopsTheBatch_data()
    {
        QTest::addColumn<int>("failure");
        QTest::addColumn<QString>("name");
        QTest::newRow("rate limit") << int(Failure::RateLimit) << QStringLiteral("[요청 제한]");
        QTest::newRow("check repeats") << int(Failure::Challenge) << QStringLiteral("[접속 확인 반복]");
    }

    void builtInBrowserStopsTheBatch()
    {
        QFETCH(int, failure);
        QFETCH(QString, name);
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        FakeLoader loader;
        loader.refuse("https://onejav.com/search/1111111", Failure(failure), "stop here", true);
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222\n3333333")}, temp.path(), error,
                                 nullptr, &loader));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(loader.pages.size(), 1);
        QCOMPARE(loader.closeCount, 1);
        QCOMPARE(downloader.stopReason(), QString("stop here"));
        QVERIFY(QString::fromUtf8(readFile(downloader.logPath())).contains(name));
    }

    void builtInBrowserSkipsAndStopsFromItsWindow()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        FakeLoader loader;
        loader.silent = true;
        TestNetwork network;
        OneJavDownloader downloader(network);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222\n3333333")}, temp.path(), error,
                                 nullptr, &loader));
        QTRY_COMPARE(loader.pages.size(), 1);
        emit loader.skipRequested();
        QVERIFY(loader.statuses.last().contains("2222222")); // shown before it is requested
        QTRY_COMPARE_WITH_TIMEOUT(loader.pages.size(), 2, 5000);
        emit loader.stopRequested();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(loader.closeCount, 1);
        QVERIFY(!downloader.busy());
        QTest::qWait(2500);
        QCOMPARE(loader.pages.size(), 2);
    }

    void triesAgainUntilTheRequestWorks()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        const QString search = "https://onejav.com/search/1111111";
        const QString file = "https://onejav.com/torrent/1111111/download/1/a.torrent";
        FakeLoader loader;
        loader.refuseFirst(search, Failure::Connection, QStringLiteral("60초 안에 끝나지 않음"));
        loader.refuseFirst(search, Failure::Engine, QStringLiteral("엔진 화면 프로세스 종료"));
        loader.answer(search, "<a href='/torrent/1111111/download/1/a.torrent'>a</a>");
        loader.refuseFirst(file, Failure::Download, QStringLiteral("다운로드 중단"));
        loader.answerFirst(file, "<html>busy</html>");
        loader.answer(file, torrentNamed("1111111"));
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        downloader.setRetryPolicy(2, 0); // the file needs both: its count starts again
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111")}, temp.path(), error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);

        QCOMPARE(loader.pages.size(), 3);
        QCOMPARE(loader.files.size(), 3);
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 0);
        QCOMPARE(readFile(temp.filePath("a.torrent")), torrentNamed("1111111"));
        QVERIFY(downloader.numberResults().at(0).status == NumberResult::Status::Saved);
        QVERIFY(downloader.numberResults().at(0).error.isEmpty());
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        for (const auto &expected : {QStringLiteral("60초 안에 끝나지 않음 · 0초 뒤 다시 시도 (1/2)"),
                                     QStringLiteral("엔진 화면 프로세스 종료 · 0초 뒤 다시 시도 (2/2)"),
                                     QStringLiteral("다운로드 중단 · 0초 뒤 다시 시도 (1/2)"),
                                     QStringLiteral("유효한 .torrent 응답이 아님 · 0초 뒤 다시 시도 (2/2)")})
            QVERIFY2(text.contains(expected), qPrintable(expected + '\n' + text));
        QVERIFY(!text.contains(QStringLiteral("실패 분류")));
    }

    void goesOnToTheNextNumberAfterTheLastRetry()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        const QString one = "https://onejav.com/search/1111111";
        const QString two = "https://onejav.com/search/2222222";
        FakeLoader loader;
        loader.refuse(one, Failure::Connection, QStringLiteral("연결 실패: reset"));
        loader.refuseFirst(two, Failure::Connection, QStringLiteral("연결 실패: reset"));
        loader.answer(two, "<a href='/none'>none</a>");
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        downloader.setRetryPolicy(2, 0);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222")}, temp.path(), error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);

        QCOMPARE(loader.pages, QList<QUrl>({QUrl(one), QUrl(one), QUrl(one), QUrl(two), QUrl(two)}));
        QCOMPARE(finished.first().at(1).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QVERIFY(!finished.first().at(3).toBool());
        const auto numbers = downloader.numberResults();
        QCOMPARE(numbers.at(0).error, QStringLiteral("연결 실패: reset (2번 다시 시도함)"));
        QVERIFY(numbers.at(1).status == NumberResult::Status::NoLink);
        QVERIFY(numbers.at(1).error.isEmpty());
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        for (const auto &expected : {QStringLiteral("1111111: 연결 실패: reset (2번 다시 시도함) [연결 실패]"),
                                     QStringLiteral("[2222222] 연결 실패: reset · 0초 뒤 다시 시도 (1/2)")})
            QVERIFY2(text.contains(expected), qPrintable(expected + '\n' + text));
    }

    void doesNotRetryWhatWouldFailAgain()
    {
        QTemporaryDir temp;
        QTemporaryDir logs;
        QVERIFY(temp.isValid() && logs.isValid());
        const QString search = "https://onejav.com/search/";
        const QString big = "https://onejav.com/torrent/3333333/download/1/a.torrent";
        const QString unsaved = "https://onejav.com/torrent/5555555/download/1/a.torrent";
        FakeLoader loader;
        loader.refuse(search + "1111111", Failure::Blocked, QStringLiteral("요청 실패 (HTTP 403)"));
        loader.answer(search + "2222222", "<html></html>");
        loader.answer(search + "3333333", "<a href='/torrent/3333333/download/1/a.torrent'>a</a>");
        loader.refuse(big, Failure::Download, QStringLiteral("파일 크기 제한(8 MiB) 초과"));
        loader.answers[QUrl(big)].permanent = true;
        loader.answer(search + "5555555", "<a href='/torrent/5555555/download/1/a.torrent'>a</a>");
        loader.answer(unsaved, torrentNamed("5555555"));
        loader.refuse(search + "4444444", Failure::RateLimit, QStringLiteral("HTTP 429"), true);
        // The folder disappears while the file is on its way.
        loader.onLoadFile = [&](const QUrl &url)
        {
            if (url == QUrl(unsaved))
                QDir(temp.path()).removeRecursively();
        };
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setLogDirectory(logs.path());
        downloader.setRetryPolicy(3, 0);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222\n3333333\n5555555\n4444444")},
                                 temp.path(), error, nullptr, &loader));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);

        QCOMPARE(loader.pages.size(), 5); // one request for each
        QCOMPARE(loader.files.size(), 2);
        QCOMPARE(finished.first().at(2).toInt(), 5);
        const QString text = QString::fromUtf8(readFile(downloader.logPath()));
        QVERIFY2(!text.contains(QStringLiteral("다시 시도")), qPrintable(text));
    }

    void retriesTheQtRequestsButNotAnOversizedFile()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QUrl search("https://onejav.com/search/1111111");
        const QUrl file("https://onejav.com/torrent/1111111/download/1/a.torrent");
        const QUrl other("https://onejav.com/search/2222222");
        const QUrl big("https://onejav.com/torrent/2222222/download/2/b.torrent");
        TestNetwork network;
        network.earlier[search] = {{500, {}}, {0, {}}}; // a server error, then no answer
        network.responses[search] = {200, "<a href='/torrent/1111111/download/1/a.torrent'>a</a>"};
        network.responses[file] = {200, torrentNamed("a")};
        network.responses[other] = {200, "<a href='/torrent/2222222/download/2/b.torrent'>b</a>"};
        network.responses[big] = {200, QByteArray(8 * 1024 * 1024 + 1, 'd')};
        OneJavDownloader downloader(network);
        downloader.setRetryPolicy(2, 0);
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222")}, temp.path(), error));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);

        QCOMPARE(network.requests, QList<QUrl>({search, search, search, file, other, big}));
        QCOMPARE(finished.first().at(0).toInt(), 1);
        QCOMPARE(finished.first().at(2).toInt(), 1);
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList{"a.torrent"});
    }

    void restsForTheWholeDelayBeforeTryingAgain()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString search = "https://onejav.com/search/1111111";
        FakeLoader loader;
        loader.refuseFirst(search, Failure::Connection, QStringLiteral("연결 실패: reset"));
        loader.answer(search, "<a href='/none'>none</a>");
        TestNetwork network;
        OneJavDownloader downloader(network);
        downloader.setRetryPolicy(1, 3500); // longer than the 2 s kept between any requests
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QString error;
        QVERIFY(downloader.start({fromComment("1111111")}, temp.path(), error, nullptr, &loader));
        QTRY_COMPARE(loader.pages.size(), 1);
        QElapsedTimer rest;
        rest.start();
        QTRY_COMPARE_WITH_TIMEOUT(loader.pages.size(), 2, 10000);
        QVERIFY2(rest.elapsed() >= 3000, qPrintable(QString::number(rest.elapsed())));
        QTRY_COMPARE(finished.size(), 1);
    }

    void restsBetweenTriesAndStopsAtOnce_data()
    {
        QTest::addColumn<QString>("how");
        QTest::newRow("skip button") << QStringLiteral("skip");
        QTest::newRow("stop button") << QStringLiteral("stop");
        QTest::newRow("cancel from the progress signal") << QStringLiteral("signal");
    }

    void restsBetweenTriesAndStopsAtOnce()
    {
        QFETCH(QString, how);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString one = "https://onejav.com/search/1111111";
        const QString two = "https://onejav.com/search/2222222";
        FakeLoader loader;
        loader.refuse(one, Failure::Connection, QStringLiteral("연결 실패: reset"));
        loader.answer(two, "<a href='/none'>none</a>");
        TestNetwork network;
        OneJavDownloader downloader(network);
        QCOMPARE(downloader.retryLimit(), 10);
        QCOMPARE(downloader.retryDelayMs(), 60000);
        downloader.setRetryPolicy(10, 3000); // short enough to wait it out below
        QSignalSpy finished(&downloader, &OneJavDownloader::finished);
        QStringList shown;
        connect(&downloader, &OneJavDownloader::progress, &downloader,
                [&](int, int, const QString &text)
        {
            shown << text;
            if (how == "signal" && text.contains(QStringLiteral("다시 시도")))
                downloader.cancel();
        });
        QString error;
        QVERIFY(downloader.start({fromComment("1111111\n2222222")}, temp.path(), error, nullptr, &loader));
        const QString rest = QStringLiteral("연결 실패: reset · 3초 뒤 다시 시도 (1/10)");
        QTRY_VERIFY(shown.join('\n').contains(rest));
        QVERIFY(loader.statuses.join('\n').contains(rest));

        if (how == "skip")
            emit loader.skipRequested();
        else if (how == "stop")
            emit loader.stopRequested();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
        QTest::qWait(3500); // the rest would have ended by now

        QCOMPARE(loader.pages, how == "skip" ? QList<QUrl>({QUrl(one), QUrl(two)})
                                             : QList<QUrl>({QUrl(one)}));
        QCOMPARE(finished.size(), 1);
        QVERIFY(!downloader.busy());
        QVERIFY(downloader.numberResults().at(0).status
                == (how == "skip" ? NumberResult::Status::Skipped : NumberResult::Status::NotRun));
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
};

QTEST_GUILESS_MAIN(CoreTests)
#include "CoreTests.moc"
