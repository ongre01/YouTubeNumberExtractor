#include "YouTubeApiClient.h"

#include "CommentAnalyzer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <utility>

YouTubeApiClient::YouTubeApiClient(QObject *parent)
    : QObject(parent)
{
}

void YouTubeApiClient::setApiKey(const QString &key)
{
    m_apiKey = key.trimmed();
}

bool YouTubeApiClient::busy() const
{
    return m_busy;
}

void YouTubeApiClient::testApiKey()
{
    if (m_busy || m_apiKey.isEmpty())
        return;

    // Use the exact same request builder and videos.list endpoint as extraction.
    m_busy = true;
    m_cancelRequested = false;
    getJson("videos", {{"part", "snippet"}, {"id", "xXRHJXM92iQ"}},
            [this](const QJsonObject &object, const QString &error)
    {
        m_busy = false;
        if (!error.isEmpty())
        {
            emit apiKeyTestFinished(false, error);
            return;
        }
        const QJsonArray items = object.value("items").toArray();
        if (items.isEmpty())
        {
            emit apiKeyTestFinished(false,
                                    QStringLiteral("API 호출은 성공했지만 테스트 영상 정보가 비어 있습니다."));
            return;
        }
        const QString title = items.first().toObject().value("snippet").toObject()
                                  .value("title").toString();
        emit apiKeyTestFinished(true, QStringLiteral("videos.list 호출 성공: %1").arg(title));
    });
}

void YouTubeApiClient::start(const QString &videoId, int maxCommentPages)
{
    if (m_busy || videoId.isEmpty())
        return;

    m_result = VideoResult();
    m_result.videoId = videoId;
    m_maxCommentPages = qBound(1, maxCommentPages, 20);
    m_cancelRequested = false;
    m_busy = true;
    fetchMetadata();
}

void YouTubeApiClient::cancel()
{
    if (!m_busy)
        return;
    m_cancelRequested = true;
    if (m_reply)
        m_reply->abort();
    else
    {
        m_busy = false;
        emit cancelled();
    }
}

void YouTubeApiClient::getJson(const QString &endpoint,
                               const QList<QPair<QString, QString>> &parameters,
                               JsonCallback callback)
{
    QUrl url(QStringLiteral("https://www.googleapis.com/youtube/v3/") + endpoint);
    QUrlQuery query;
    for (const auto &parameter : parameters)
        query.addQueryItem(parameter.first, parameter.second);
    query.addQueryItem("key", m_apiKey);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setTransferTimeout(20000);
    request.setRawHeader("Accept", "application/json");
    QNetworkReply *reply = m_network.get(request);
    m_reply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, callback = std::move(callback)]()
    {
        // Never include the request URL in error messages: it contains the API key.
        const QByteArray body = reply->readAll();
        const auto networkError = reply->error();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (m_reply == reply)
            m_reply = nullptr;
        if (m_cancelRequested)
        {
            m_busy = false;
            emit cancelled();
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        const QJsonObject object = document.isObject() ? document.object() : QJsonObject();

        if (networkError != QNetworkReply::NoError || status >= 400)
        {
            const QJsonObject detail = object.value("error").toObject();
            const QJsonArray errors = detail.value("errors").toArray();
            const QString reason = errors.isEmpty() ? QString() : errors.first().toObject().value("reason").toString();
            QString message = detail.value("message").toString();
            if (reason == "commentsDisabled")
                message = QStringLiteral("이 영상은 댓글이 비활성화되어 있습니다.");
            if (message.isEmpty())
                message = QStringLiteral("네트워크/API 오류 (HTTP %1, 네트워크 코드 %2)")
                              .arg(status).arg(static_cast<int>(networkError));
            // Never disclose an API key even if an upstream error body echoes it.
            if (!m_apiKey.isEmpty())
                message.replace(m_apiKey, QStringLiteral("[REDACTED]"));
            callback({}, QStringLiteral("HTTP %1%2: %3")
                         .arg(status)
                         .arg(reason.isEmpty() ? QString()
                                               : QStringLiteral(" / ") + reason)
                         .arg(message));
            return;
        }

        if (parseError.error != QJsonParseError::NoError || !document.isObject())
        {
            callback({}, QStringLiteral("유효하지 않은 API JSON 응답입니다."));
            return;
        }
        callback(object, {});
    });
}

void YouTubeApiClient::fetchMetadata()
{
    emit progress(QStringLiteral("%1: 영상 정보 조회").arg(m_result.videoId));
    getJson("videos", {{"part", "snippet"}, {"id", m_result.videoId}},
            [this](const QJsonObject &object, const QString &error)
    {
        if (!error.isEmpty())
        {
            finish(error);
            return;
        }
        const QJsonArray items = object.value("items").toArray();
        if (items.isEmpty())
        {
            finish(QStringLiteral("영상이 없거나 API에서 조회할 수 없습니다."));
            return;
        }
        const QJsonObject snippet = items.first().toObject().value("snippet").toObject();
        m_result.title = snippet.value("title").toString();
        m_result.ownerChannelId = snippet.value("channelId").toString();
        fetchCommentPage({});
    });
}

void YouTubeApiClient::fetchCommentPage(const QString &pageToken)
{
    emit progress(QStringLiteral("%1: 댓글 %2페이지 조회")
                      .arg(m_result.videoId).arg(m_result.pagesScanned + 1));
    QList<QPair<QString, QString>> parameters{
        {"part", "snippet"}, {"videoId", m_result.videoId},
        {"maxResults", "100"}, {"order", "relevance"}, {"textFormat", "plainText"}
    };
    if (!pageToken.isEmpty())
        parameters.append({"pageToken", pageToken});

    getJson("commentThreads", parameters, [this](const QJsonObject &object, const QString &error)
    {
        if (!error.isEmpty())
        {
            finish(error);
            return;
        }
        m_result.pagesScanned++;
        const QJsonArray items = object.value("items").toArray();
        for (const QJsonValue &value : items)
        {
            const QJsonObject thread = value.toObject();
            const QJsonObject comment = thread.value("snippet").toObject()
                                            .value("topLevelComment").toObject();
            if (comment.isEmpty())
                continue;
            m_result.commentsScanned++;
            const QJsonObject snippet = comment.value("snippet").toObject();
            const QString authorChannelId = snippet.value("authorChannelId").toObject()
                                                    .value("value").toString();
            const bool isOwner = !m_result.ownerChannelId.isEmpty()
                                 && authorChannelId == m_result.ownerChannelId;
            const auto found = CommentAnalyzer::extract(snippet.value("textDisplay").toString(),
                                                       snippet.value("authorDisplayName").toString(),
                                                       comment.value("id").toString(), isOwner);
            for (const NumberCandidate &candidate : found)
                m_result.candidates.append(candidate);
        }

        const QString nextToken = object.value("nextPageToken").toString();
        if (!nextToken.isEmpty() && m_result.pagesScanned < m_maxCommentPages)
        {
            fetchCommentPage(nextToken);
            return;
        }
        m_result.pagesLimited = !nextToken.isEmpty();
        m_result.fetched = true;
        std::stable_sort(m_result.candidates.begin(), m_result.candidates.end(),
                         [](const NumberCandidate &a, const NumberCandidate &b)
        {
            return a.rank() > b.rank();
        });
        finish();
    });
}

void YouTubeApiClient::finish(const QString &error)
{
    m_result.error = error;
    m_busy = false;
    emit videoFinished(m_result);
}
