#include "session.hpp"
#include "useragent.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUuid>
#include <QTimer>
#include <QSize>
#include <algorithm>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace mr
{
QString Quality::label() const
{
    return QString("%1  %2×%3 / %4 fps / %5 + %6 kbps")
        .arg(name)
        .arg(width)
        .arg(height)
        .arg(fps)
        .arg(video)
        .arg(audio);
}
void Quality::applyRate(const QJsonObject &owned)
{
    auto key = level.isEmpty() ? QString("high") : level == "normal" ? QString("middle") : level;
    int rate = owned["custom_video_bitrates"].toObject()[key].toInt();
    if (rate > 0)
        video = rate;
}
QList<Quality> qualities(const QJsonObject &settings, const QJsonObject &owned)
{
    QList<Quality> list;
    for (auto entry : settings["streaming_settings"].toArray()) {
        auto p = entry.toObject();
        if (!p["video_codec"].toString().startsWith("avc1", Qt::CaseInsensitive) ||
            p["audio_codec"].toString() != "mp4a.40.2")
            continue;
        Quality q{p["name"].toString("Web"),
                  {},
                  p["width"].toInt(),
                  p["height"].toInt(),
                  p["fps"].toInt(),
                  p["video_bitrate"].toInt() / 1000,
                  p["audio_bitrate"].toInt() / 1000};
        q.applyRate(owned);
        if (q.width > 0 && q.height > 0 && q.fps > 0 && q.video > 0 && q.audio > 0)
            list.append(q);
    }
    auto resolutions = owned["custom_resolutions"].toObject();
    const auto high = owned["high_quality_available"];
    // Android g20.c chooses these complete dimensions by display aspect and quality tier.
    static constexpr QSize androidSizes[][3] = {
        {{480, 854}, {360, 640}, {240, 426}}, {{408, 952}, {336, 784}, {216, 504}},
        {{432, 936}, {336, 728}, {240, 520}}, {{432, 912}, {360, 760}, {216, 456}},
        {{432, 888}, {360, 740}, {216, 444}}, {{432, 864}, {360, 720}, {240, 480}},
        {{480, 768}, {360, 576}, {240, 384}}, {{528, 704}, {432, 576}, {240, 320}}};
    const Quality tiers[] = {{"Android 高", "high", 0, 0, 20, 1048, 64},
                             {"Android 標準", "normal", 0, 0, 20, 524, 64},
                             {"Android 低", "low", 0, 0, 15, 262, 64}};
    for (int tier = 0; tier < 3; ++tier) {
        if (tier == 0 && !(high.toBool() || high.toInt() == 1))
            continue;
        Quality q = tiers[tier];
        q.applyRate(owned);
        const QString value = resolutions[QString("hml").mid(tier, 1)].toString();
        if (value.isEmpty()) {
            for (const auto &sizes : androidSizes) {
                q.width = sizes[tier].width();
                q.height = sizes[tier].height();
                list.append(q);
            }
        } else {
            const auto dims = value.split('x', Qt::KeepEmptyParts, Qt::CaseInsensitive);
            if (dims.size() != 2 || dims[0].toInt() <= 0 || dims[1].toInt() <= 0)
                continue;
            q.width = dims[0].toInt();
            q.height = dims[1].toInt();
            list.append(q);
        }
    }
    auto rank = [](const Quality &q) {
        return std::tuple(qint64(q.width) * q.height, q.fps, q.video, q.audio);
    };
    std::stable_sort(list.begin(), list.end(), [&](auto &a, auto &b) { return rank(a) > rank(b); });
    return list;
}
struct SessionCookies {
    std::mutex mutex;
    QList<QNetworkCookie> values;
};
// Each network manager owns its Qt objects on its own thread. Cookie changes belong to the live session.
class Jar : public QNetworkCookieJar
{
    class LocalJar : public QNetworkCookieJar {
      public:
        using QNetworkCookieJar::allCookies;
        using QNetworkCookieJar::setAllCookies;
    };
    mutable LocalJar local;
    std::shared_ptr<SessionCookies> shared;

  public:
    explicit Jar(std::shared_ptr<SessionCookies> cookies) : shared(std::move(cookies)) {}
    QList<QNetworkCookie> cookiesForUrl(const QUrl &url) const override
    {
        std::lock_guard lock(shared->mutex);
        local.setAllCookies(shared->values);
        return local.cookiesForUrl(url);
    }
    bool setCookiesFromUrl(const QList<QNetworkCookie> &cookies, const QUrl &url) override
    {
        std::lock_guard lock(shared->mutex);
        local.setAllCookies(shared->values);
        bool changed = local.setCookiesFromUrl(cookies, url);
        shared->values = local.allCookies();
        return changed;
    }
};
Api::Api(Session &s, QUrl origin) : session(s), base(std::move(origin))
{
    const bool first = !s.cookies;
    if (first)
        s.cookies = std::make_shared<SessionCookies>();
    auto jar = new Jar(s.cookies);
    network.setCookieJar(jar);
    if (first) {
        QNetworkCookie cookie("mr_id", s.id);
        cookie.setSecure(true);
        cookie.setPath("/");
        jar->setCookiesFromUrl({cookie}, base);
    }
    if (s.uuid.isEmpty())
        s.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
}
// Percent-encode each value once, including literal '+' and '&' in titles.
static QByteArray encode(const QUrlQuery &args)
{
    QByteArrayList pairs;
    for (const auto &[key, value] : args.queryItems(QUrl::FullyDecoded))
        pairs << QUrl::toPercentEncoding(key) + "=" + QUrl::toPercentEncoding(value);
    return pairs.join('&');
}
QNetworkReply *Api::submit(QString path, QUrlQuery args, bool post, bool form)
{
    auto url = base.resolved(QUrl(path));
    auto data = encode(args);
    if (!form)
        url.setQuery(QString::fromLatin1(data), QUrl::StrictMode);
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setRawHeader("User-Agent", UserAgent);
    req.setRawHeader("Referer", base.resolved(QUrl("/stream")).toEncoded());
    if (path.startsWith("/api/")) {
        req.setRawHeader("Accept", "application/json");
        req.setRawHeader("X-MR-ID", session.id);
        req.setRawHeader("X-UUID", session.uuid);
        req.setRawHeader("X-IDFV", session.uuid);
        if (!session.csrf.isEmpty())
            req.setRawHeader("X-CSRF-Token", session.csrf);
    }
    if (post)
        req.setRawHeader("Origin", base.toEncoded());
    if (post)
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    req.setTransferTimeout(10000);
    return post ? network.post(req, form ? data : QByteArray{}) : network.get(req);
}
static QByteArray checkedBody(QNetworkReply &reply, const QString &path)
{
    const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300 || reply.error() != QNetworkReply::NoError)
        throw std::runtime_error(QString("%1 に失敗しました (HTTP %2, network %3)。")
                                     .arg(path)
                                     .arg(status)
                                     .arg(reply.error())
                                     .toStdString());
    return reply.readAll();
}
QByteArray Api::request(QString path, QUrlQuery args, bool post, bool form)
{
    std::unique_ptr<QNetworkReply> reply(submit(path, args, post, form));
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, reply.get(), &QNetworkReply::abort);
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    deadline.start(10000);
    if (!reply->isFinished())
        loop.exec();
    return checkedBody(*reply, path);
}
static QJsonObject parseJson(const QString &path, const QByteArray &bytes)
{
    if (bytes.isEmpty() && (path.endsWith("heartbeat") || path.endsWith("live_end")))
        return {};
    auto doc = QJsonDocument::fromJson(bytes);
    auto obj = doc.object();
    if (!doc.isObject() || obj["status"].toObject()["ok"].toInt(1) == 0 || obj["error"].isObject() ||
        obj["error"].toBool() || !obj["error"].toString().isEmpty() ||
        !obj["Error"].toObject()["Message"].toString().isEmpty())
        throw std::runtime_error((path + " の応答を確認してください。").toStdString());
    return obj;
}
QJsonObject Api::json(QString path, QUrlQuery args, bool post, bool form)
{
    return parseJson(path, request("/api/" + path, args, post, form));
}
QNetworkReply *Api::commentHistory()
{
    return submit("/api/live/live_comments", {{"live_id", session.live}}, false, false);
}
QNetworkReply *Api::postComment(const QString &text)
{
    return submit("/api/live/live_comment",
                  {{"live_id", session.live}, {"comment", QUrl::toPercentEncoding(text)}, {"type", "1"}},
                  true, false);
}
QJsonObject Api::commentResult(QNetworkReply &reply)
{
    auto path = reply.url().path();
    auto body = checkedBody(reply, path);
    if (reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 204)
        return {};
    return parseJson(path, body);
}
QList<Quality> Api::prepare()
{
    auto page = QString::fromUtf8(request("/stream", {}, false));
    static const QRegularExpression tag(R"(<meta\b[^>]*\bname\s*=\s*['"]csrf-token['"][^>]*>)",
                                        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression content(R"(\bcontent\s*=\s*['"]([^'"]*)['"])",
                                            QRegularExpression::CaseInsensitiveOption);
    session.csrf = content.match(tag.match(page).captured()).captured(1).toUtf8();
    auto settings = json("user/broadcast_settings", {}, false);
    auto owned = json("live/live_create");
    session.live = owned["live_id"].toVariant().toString();
    if (session.live.isEmpty())
        throw std::runtime_error("配信枠を取得できません。MR_ID を確認してください。");
    return qualities(settings, owned);
}
QUrl Api::start(const std::atomic_bool &stop)
{
    QUrlQuery edit{{"live_id", session.live},
                   {"title", QUrl::toPercentEncoding(session.title)},
                   {"app_id", ""},
                   {"description", ""},
                   {"orientation_v2", "1"},
                   {"is_catalog_emomo_enabled", "0"}};
    json("live/live_edit", edit);
    if (stop)
        throw std::runtime_error("配信開始を取り消しました。");
    QUrlQuery args{{"live_id", session.live}};
    bool android = !session.quality.level.isEmpty();
    if (android) {
        args.addQueryItem("quality_level", session.quality.level);
        for (auto key :
             {"is_muted", "selected_thumbnail_frame_id", "is_wired_headset_connected", "is_earphone_mode",
              "speech_synthesizer_enabled", "enabled_customize_hash_tags", "is_omotenashi"})
            args.addQueryItem(key, "0");
        args.addQueryItem("app_id", "");
    }
    auto owned = json("live/live_start", args, true, android);
    session.broadcastHost = owned["broadcast_host"].toString();
    session.broadcastKey = owned["broadcast_key"].toString();
    session.quality.applyRate(owned);
    QUrl url(owned["streaming_upload_url3"].toString(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "wss" || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        url.hasFragment())
        throw std::runtime_error("開始応答に有効な WSS URL がありません。");
    return url;
}
void Api::pollHeartbeat()
{
    QCoreApplication::processEvents();
    if (heartbeatReply) {
        if (!heartbeatReply->isFinished())
            return;
        auto reply = std::exchange(heartbeatReply, nullptr);
        auto error = reply->error();
        auto status = QJsonDocument::fromJson(reply->readAll()).object();
        delete reply;
        if (error != QNetworkReply::NoError || status["status"].toObject()["ok"].toInt(1) == 0 ||
            status["error"].isObject())
            throw std::runtime_error("heartbeat に失敗しました。");
    }
    if (nextHeartbeat.isValid() && nextHeartbeat.elapsed() < 60000)
        return;
    nextHeartbeat.start();
    heartbeatReply =
        submit("/api/live/live_heartbeat",
               {{"live_id", session.live}, {"is_muted", "0"}, {"is_app_foreground", "1"}}, true, false);
}
void Api::end()
{
    session.broadcastHost.clear();
    session.broadcastKey.clear();
    if (heartbeatReply && !heartbeatReply->isFinished())
        heartbeatReply->abort();
    if (!session.live.isEmpty())
        json("live/live_end", {{"live_id", std::exchange(session.live, {})}});
}
} // namespace mr
