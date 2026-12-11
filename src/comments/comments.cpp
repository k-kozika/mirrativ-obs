#include "comments.hpp"
#include "network/useragent.hpp"
#include "plugin.hpp"
#include <QHBoxLayout>
#include <QNetworkReply>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace mr
{
Comments::Comments(std::shared_ptr<const Session> active)
    : room(std::move(active)), session(*room), api(session), socket(serviceOrigin().toString())
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    connection.setTextFormat(Qt::PlainText);
    layout->addWidget(&connection);
    layout->addWidget(&list, 1);
    auto composer = new QHBoxLayout;
    draft.setObjectName("mirrativ-comment-input");
    draft.setPlaceholderText("コメントを入力");
    draft.setAccessibleName("コメントを入力");
    draft.setMaxLength(100);
    send.setObjectName("mirrativ-comment-send");
    send.setText("投稿");
    composer->addWidget(&draft, 1);
    composer->addWidget(&send);
    layout->addLayout(composer);
    postError.setTextFormat(Qt::PlainText);
    postError.setWordWrap(true);
    postError.hide();
    layout->addWidget(&postError);
    connect(&draft, &QLineEdit::textChanged, this, [this] { updateSend(); });
    connect(&draft, &QLineEdit::returnPressed, this, [this] { post(); });
    connect(&send, &QPushButton::clicked, this, [this] { post(); });
    updateSend();

    socket.setMaxAllowedIncomingMessageSize(64 * 1024);
    socket.setMaxAllowedIncomingFrameSize(64 * 1024);
    retry.setSingleShot(true);
    watchdog.setSingleShot(true);
    connect(&retry, &QTimer::timeout, this, [this] { open(); });
    connect(&watchdog, &QTimer::timeout, this, [this] {
        if (socket.state() != QAbstractSocket::ConnectedState || awaitingAck) {
            reconnect();
            return;
        }
        socket.sendTextMessage("PING");
        awaitingAck = true;
        watchdog.start(60000);
    });
    connect(&socket, &QWebSocket::connected, this, [this] {
        socket.sendTextMessage("SUB\t" + session.broadcastKey);
        retryMs = 2000;
        awaitingAck = false;
        watchdog.start(60000);
        connection.setText("コメント");
        fetchHistory();
    });
    connect(&socket, &QWebSocket::textMessageReceived, this, [this](const QString &frame) {
        if (frame.startsWith("ACK\t"))
            awaitingAck = false;
        else
            list.receive(frame, session.broadcastKey);
    });
    connect(&socket, &QWebSocket::disconnected, this, [this] { reconnect(); });
    connect(&socket, &QWebSocket::errorOccurred, this, [this] { reconnect(); });

    // Mirrativ's HTTPS client uses WSS on the HTTPS port, even when broadcast_port is supplied for TCP.
    endpoint.setScheme("wss");
    endpoint.setHost(session.broadcastHost);
    endpoint.setPort(serviceOrigin().port(443));
    if (endpoint.isValid() && !endpoint.host().isEmpty() && !session.broadcastKey.isEmpty())
        open();
    else {
        connection.setText("コメントのリアルタイム接続情報がありません。");
        fetchHistory();
    }
}
Comments::~Comments()
{
    disconnect(&socket, nullptr, this, nullptr);
    if (socket.state() == QAbstractSocket::ConnectedState) {
        socket.sendTextMessage("UNS\t" + session.broadcastKey);
        socket.close();
    }
    for (auto reply : {history, posting})
        if (reply) {
            disconnect(reply, nullptr, this, nullptr);
            reply->abort();
        }
}
void Comments::open()
{
    connection.setText("コメントに接続中…");
    watchdog.start(10000);
    QNetworkRequest request(endpoint);
    request.setRawHeader("User-Agent", UserAgent);
    socket.open(request);
}
void Comments::reconnect()
{
    if (retry.isActive())
        return;
    watchdog.stop();
    connection.setText("コメント再接続待ち…");
    retry.start(retryMs);
    retryMs = std::min(30000, retryMs * 2);
    socket.abort();
}
void Comments::fetchHistory()
{
    if (history) {
        disconnect(history, nullptr, this, nullptr);
        history->abort();
        history->deleteLater();
    }
    const auto start = list.historyStart();
    history = api.commentHistory();
    connect(history, &QNetworkReply::finished, this, [this, start] {
        auto reply = std::exchange(history, nullptr);
        reply->deleteLater();
        try {
            list.addHistory(Api::commentResult(*reply)["comments"].toArray(), start);
        } catch (const std::exception &) {
            if (socket.state() == QAbstractSocket::ConnectedState)
                connection.setText("コメント受信中（履歴取得失敗）");
        }
    });
}
void Comments::updateSend()
{
    send.setEnabled(!posting && !draft.text().trimmed().isEmpty());
}
void Comments::post()
{
    const auto text = draft.text().trimmed();
    if (posting || text.isEmpty())
        return;
    {
        std::lock_guard lock(state().mutex);
        if (room != state().commentSession)
            return;
        posting = api.postComment(text);
    }
    draft.setReadOnly(true);
    updateSend();
    postError.hide();
    connect(posting, &QNetworkReply::finished, this, [this] {
        auto reply = std::exchange(posting, nullptr);
        reply->deleteLater();
        try {
            Api::commentResult(*reply);
            draft.clear();
        } catch (const std::exception &e) {
            postError.setText(QString("投稿を確認できません。%1").arg(QString::fromUtf8(e.what())));
            postError.show();
        }
        draft.setReadOnly(false);
        updateSend();
    });
}
} // namespace mr
