#pragma once
#include <QUrl>
#include <atomic>
#include <memory>

namespace mr
{
// All calls run on the output worker. Reads stay active to process ping/close.
class Socket
{
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit Socket(const std::atomic_bool &stop);
    ~Socket();
    void connect(const QUrl &);
    void send(const QByteArray &);
    void poll();
    void close();
};
} // namespace mr
