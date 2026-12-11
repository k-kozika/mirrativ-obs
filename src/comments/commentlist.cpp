#include "commentlist.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QScrollBar>
#include <algorithm>
#include <utility>

namespace mr
{
CommentList::CommentList()
{
    setAccessibleName("配信コメント");
    setWordWrap(true);
    setTextElideMode(Qt::ElideNone);
    setResizeMode(QListView::Adjust);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    batch.setSingleShot(true);
    batch.setInterval(40);
    connect(&batch, &QTimer::timeout, this, [this] { flush(); });
}
void CommentList::receive(const QString &frame, const QString &channel)
{
    const auto prefix = "MSG\t" + channel + '\t';
    if (!frame.startsWith(prefix))
        return;
    const auto obj = QJsonDocument::fromJson(frame.sliced(prefix.size()).toUtf8()).object();
    if (obj["t"].toInt() != 1 || obj["cm"].toString().isEmpty())
        return;
    const auto id = obj["lci"].toVariant().toString();
    if (!id.isEmpty() && (ids.contains(id) || pendingIds.contains(id)))
        return;
    if (pending.size() == Limit)
        pendingIds.remove(pending.takeFirst().id);
    if (!id.isEmpty())
        pendingIds.insert(id);
    pending.append({id, obj["ac"].toString(), obj["cm"].toString()});
    if (!batch.isActive())
        batch.start();
}
bool CommentList::insert(int row, const Entry &entry)
{
    if (entry.body.isEmpty() || (!entry.id.isEmpty() && ids.contains(entry.id)))
        return false;
    const QString line = entry.name.isEmpty() ? entry.body : entry.name + "　" + entry.body;
    auto item = new QListWidgetItem(line);
    item->setData(Qt::UserRole, entry.id);
    insertItem(row, item);
    if (!entry.id.isEmpty())
        ids.insert(entry.id, item);
    return true;
}
void CommentList::trim()
{
    while (count() > Limit) {
        auto item = takeItem(0);
        ids.remove(item->data(Qt::UserRole).toString());
        delete item;
    }
}
CommentList::Position CommentList::position() const
{
    auto bar = verticalScrollBar();
    auto top = indexAt(QPoint(0, 0));
    return {bar->value() == bar->maximum(), top, visualRect(top).top()};
}
void CommentList::restore(const Position &pos)
{
    if (pos.atBottom)
        scrollToBottom();
    else if (pos.top.isValid()) {
        scrollTo(pos.top, QAbstractItemView::PositionAtTop);
        auto bar = verticalScrollBar();
        bar->setValue(bar->value() + visualRect(pos.top).top() - pos.offset);
    } else
        scrollToTop();
}
void CommentList::flush()
{
    if (pending.isEmpty())
        return;
    const auto pos = position();
    for (const auto &entry : std::as_const(pending))
        if (insert(count(), entry))
            ++received;
    pending.clear();
    pendingIds.clear();
    trim();
    restore(pos);
}
quint64 CommentList::historyStart()
{
    flush();
    return received;
}
void CommentList::addHistory(const QJsonArray &latestFirst, quint64 start)
{
    flush();
    const auto liveSinceRequest = received - start;
    if (liveSinceRequest >= Limit || latestFirst.isEmpty())
        return;
    // Rows after the boundary arrived over the socket while the HTTP request was pending.
    const int boundary = count() - int(liveSinceRequest);
    int newer = 0;
    for (; newer < std::min<qsizetype>(Limit, latestFirst.size()); ++newer) {
        auto id = latestFirst.at(newer).toObject()["id"].toVariant().toString();
        auto seen = ids.value(id);
        if (seen && row(seen) < boundary)
            break;
    }
    const auto pos = position();
    int next = boundary;
    while (newer > 0) {
        const auto obj = latestFirst.at(--newer).toObject();
        Entry entry{obj["id"].toVariant().toString(), obj["user_name"].toString(), obj["comment"].toString()};
        if (auto seen = ids.value(entry.id))
            next = std::max(next, row(seen) + 1);
        else if (insert(next, entry))
            ++next;
    }
    trim();
    restore(pos);
}
} // namespace mr
