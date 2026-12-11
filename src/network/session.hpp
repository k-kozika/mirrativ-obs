#pragma once
#include <QJsonObject>
#include <QElapsedTimer>
#include <QList>
#include <QNetworkCookie>
#include <QNetworkAccessManager>
#include <QUrlQuery>
#include <atomic>
#include <memory>

namespace mr
{
QUrl serviceOrigin();
struct Quality {
    QString name, level;                                      // level is empty for a browser preset
    int width = 0, height = 0, fps = 0, video = 0, audio = 0; // bitrates in kbps
    QString label() const;
    void applyRate(const QJsonObject &owned);
};
QList<Quality> qualities(const QJsonObject &settings, const QJsonObject &owned);
struct SessionCookies;
struct Session {
    QByteArray id, csrf, uuid;
    std::shared_ptr<SessionCookies> cookies;
    QString live, title, broadcastHost, broadcastKey;
    Quality quality;
};
class Api
{
    Session &session;
    QUrl base;
    QNetworkAccessManager network;
    QElapsedTimer nextHeartbeat;
    QNetworkReply *heartbeatReply = nullptr;
    QNetworkReply *submit(QString path, QUrlQuery args, bool post, bool form);
    QByteArray request(QString path, QUrlQuery args, bool post, bool form = false);
    QJsonObject json(QString path, QUrlQuery args = {}, bool post = true, bool form = false);

  public:
    explicit Api(Session &, QUrl base = serviceOrigin());
    QList<Quality> prepare();
    QUrl start(const std::atomic_bool &stop);
    QNetworkReply *commentHistory();
    QNetworkReply *postComment(const QString &text);
    static QJsonObject commentResult(QNetworkReply &reply);
    void pollHeartbeat();
    void end();
};
} // namespace mr
