#pragma once
#include "commentlist.hpp"
#include "network/session.hpp"
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QWebSocket>
#include <memory>

namespace mr
{
class Comments : public QWidget
{
  public:
    explicit Comments(std::shared_ptr<const Session> room);
    ~Comments() override;
    const std::shared_ptr<const Session> room;

  private:
    Session session;
    Api api;
    QWebSocket socket;
    QTimer retry, watchdog;
    int retryMs = 2000;
    bool awaitingAck = false;
    QUrl endpoint;
    CommentList list;
    QLabel connection, postError;
    QLineEdit draft;
    QPushButton send;
    QNetworkReply *history = nullptr, *posting = nullptr;
    void open();
    void reconnect();
    void fetchHistory();
    void post();
    void updateSend();
};
} // namespace mr
