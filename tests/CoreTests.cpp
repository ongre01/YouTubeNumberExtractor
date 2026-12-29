#include "VideoUrlParser.h"
#include "CommentAnalyzer.h"
#include "AppSettings.h"

#include <QSettings>
#include <QTemporaryDir>

#include <QtTest>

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
};

QTEST_APPLESS_MAIN(CoreTests)
#include "CoreTests.moc"
