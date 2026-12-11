#include "comments/comments.hpp"
#include "plugin.hpp"
#include <QApplication>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkCookieJar>
#include <QScrollBar>
#include <cstring>
#include <stdexcept>

using namespace mr;
namespace mr
{
State &state()
{
    static State s;
    return s;
}
// A local Qt resource URL produces an asynchronous POST error without using a network.
QUrl serviceOrigin() { return QUrl("qrc:/"); }
} // namespace mr
static void check(bool ok, const char *message)
{
    if (!ok)
        throw std::runtime_error(message);
}
static QString frame(int id)
{
    return QString("MSG\troom\t{\"t\":1,\"lci\":%1,\"ac\":\"名前\",\"cm\":\"本文 %1\"}").arg(id);
}
static QJsonObject history(int id)
{
    return {{"id", QString::number(id)}, {"user_name", "名前"}, {"comment", QString("本文 %1").arg(id)}};
}
static void checkList()
{
    CommentList list;
    list.resize(320, 180);
    list.show();
    QApplication::processEvents();
    list.receive("MSG\tother\t{\"t\":1,\"cm\":\"wrong\"}", "room");
    list.receive("MSG\troom\tnot json", "room");
    list.receive("MSG\troom\t{\"t\":35,\"cm\":\"gift\"}", "room");
    list.receive(frame(2), "room");
    list.receive(frame(2), "room");
    list.addHistory({history(3), history(2), history(1)}, 0);
    check(list.count() == 3, "deduplicate and filter");
    for (int i = 0; i < 3; ++i)
        check(list.item(i)->text() == QString("名前　本文 %1").arg(i + 1), "initial history order");
    auto start = list.historyStart();
    list.receive(frame(5), "room");
    list.receive(frame(7), "room");
    list.addHistory({history(6), history(5), history(4), history(3), history(2)}, start);
    for (int i = 0; i < 7; ++i)
        check(list.item(i)->data(Qt::UserRole).toInt() == i + 1, "reconnect history order");
    list.receive("MSG\troom\t{\"t\":1,\"lci\":9007199254740993,\"cm\":\"<b>テスト</b>\"}", "room");
    list.receive("MSG\troom\t{\"t\":1,\"lci\":\"9007199254740993\",\"cm\":\"duplicate\"}", "room");
    list.historyStart();
    check(list.count() == 8 && list.item(7)->text() == "<b>テスト</b>", "integer id and literal text");

    for (int i = 10; i <= 560; ++i)
        list.receive(frame(i), "room");
    for (int i = 0; i < CommentList::Limit; ++i)
        list.receive(frame(560), "room");
    list.historyStart();
    check(list.count() == CommentList::Limit && list.item(0)->data(Qt::UserRole).toInt() == 61, "row cap");
    auto bar = list.verticalScrollBar();
    check(bar->maximum() > 0 && bar->value() == bar->maximum(), "follow tail");
    bar->setValue(bar->maximum() / 2);
    auto top = list.itemAt(1, 0);
    check(top != nullptr, "top visible");
    int offset = list.visualItemRect(top).top();
    for (int i = 561; i < 590; ++i)
        list.receive(frame(i), "room");
    list.historyStart();
    check(list.itemAt(1, 0) == top && list.visualItemRect(top).top() == offset, "preserve reading position");
    bar->setValue(bar->maximum());
    list.receive(frame(590), "room");
    list.historyStart();
    check(bar->value() == bar->maximum(), "resume following");
}

class Reply : public QNetworkReply
{
    QByteArray data;
    qsizetype offset = 0;
    qint64 readData(char *out, qint64 size) override
    {
        auto n = std::min<qint64>(size, data.size() - offset);
        if (n == 0)
            return -1;
        std::memcpy(out, data.constData() + offset, n);
        offset += n;
        return n;
    }
  public:
    Reply(int status, QByteArray body) : data(std::move(body))
    {
        setUrl(QUrl("https://localhost/api/live/live_comment"));
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        open(QIODevice::ReadOnly);
    }
    void abort() override {}
};

static void checkApi()
{
    Session session;
    session.live = "room";
    session.id = "test-account";
    session.uuid = "existing-uuid";
    session.csrf = "existing-csrf";
    Api api(session, QUrl("https://localhost"));
    const QString message = "日本語 + 100% & %2F";
    auto post = api.postComment(message);
    auto req = post->request();
    check(post->operation() == QNetworkAccessManager::PostOperation && req.url().path() == "/api/live/live_comment",
          "post route");
    QUrlQuery params(req.url());
    check(params.queryItemValue("live_id") == session.live && params.queryItemValue("type") == "1" &&
          params.queryItemValue("comment", QUrl::FullyDecoded) == message, "post query encoding");
    check(req.rawHeader("X-MR-ID") == session.id && req.rawHeader("X-CSRF-Token") == session.csrf &&
          req.rawHeader("X-UUID") == session.uuid && req.rawHeader("Cookie") == "mr_id=test-account", "same session");
    post->abort();
    auto dockSession = session;
    Api dockApi(dockSession, QUrl("https://localhost"));
    auto jar = post->manager()->cookieJar();
    jar->setCookiesFromUrl({QNetworkCookie("live_session", "updated")}, QUrl("https://localhost"));
    auto get = dockApi.commentHistory();
    check(get->request().rawHeader("Cookie").contains("live_session=updated"), "session cookie rotation");
    check(get->operation() == QNetworkAccessManager::GetOperation && get->url().path() == "/api/live/live_comments" &&
          QUrlQuery(get->url()).queryItemValue("live_id") == "room", "history request");
    get->abort();

    Reply ok(200, R"({"status":{"ok":1}})"), empty(204, {}), rejected(200, R"({"status":{"ok":0}})"),
          invalid(200, "invalid"), forbidden(403, "{}");
    Api::commentResult(ok);
    Api::commentResult(empty);
    for (auto reply : {&rejected, &invalid, &forbidden}) {
        bool failed = false;
        try { Api::commentResult(*reply); } catch (const std::runtime_error &) { failed = true; }
        check(failed, "rejected post incorrectly accepted");
    }
}

static void checkComposer()
{
    auto room = std::make_shared<Session>();
    room->live = "current-room";
    state().commentSession = room;
    Comments panel(room);
    auto input = panel.findChild<QLineEdit *>("mirrativ-comment-input");
    auto send = panel.findChild<QPushButton *>("mirrativ-comment-send");
    check(input && send && !send->isEnabled(), "empty composer");
    input->setText("   ");
    check(!send->isEnabled(), "blank post");
    input->setText("送信テスト");
    emit input->returnPressed();
    check(!send->isEnabled() && input->isReadOnly(), "post in flight");
    emit input->returnPressed();
    QElapsedTimer elapsed;
    elapsed.start();
    while (input->isReadOnly() && elapsed.elapsed() < 1000)
        QApplication::processEvents();
    check(send->isEnabled() && input->text() == "送信テスト", "retain failed draft");
    bool errorVisible = false;
    for (auto label : panel.findChildren<QLabel *>())
        if (label->text().contains("投稿を確認できません") && !label->isHidden())
            errorVisible = true;
    check(errorVisible, "show post failure");
    state().commentSession.reset();
    send->click();
    check(!input->isReadOnly(), "stopped room accepted a post");
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    checkList();
    checkApi();
    checkComposer();
}
