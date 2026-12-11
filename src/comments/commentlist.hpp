#pragma once
#include <QHash>
#include <QJsonArray>
#include <QListWidget>
#include <QSet>
#include <QTimer>

namespace mr
{
class CommentList : public QListWidget
{
  public:
    static constexpr int Limit = 500;
    CommentList();
    void receive(const QString &frame, const QString &channel);
    quint64 historyStart();
    void addHistory(const QJsonArray &latestFirst, quint64 start);

  private:
    struct Entry {
        QString id, name, body;
    };
    QHash<QString, QListWidgetItem *> ids;
    QList<Entry> pending;
    QSet<QString> pendingIds;
    QTimer batch;
    quint64 received = 0;
    bool insert(int row, const Entry &entry);
    void flush();
    void trim();
    struct Position {
        bool atBottom;
        QPersistentModelIndex top;
        int offset;
    };
    Position position() const;
    void restore(const Position &);
};
} // namespace mr
