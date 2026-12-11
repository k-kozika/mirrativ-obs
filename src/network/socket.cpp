#include "socket.hpp"
#include "useragent.hpp"
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QPointer>
#include <QSslSocket>
#include <QTimer>
#include <QWebSocket>
#include <chrono>
#include <stdexcept>

namespace mr
{
using namespace std::chrono_literals;
struct Socket::Impl {
    const std::atomic_bool &stop;
    QEventLoop events;
    QTimer wakeup;
    QPointer<QSslSocket> transport;
    bool failed = false;
    QWebSocket socket{QStringLiteral("https://www.mirrativ.com")};

    explicit Impl(const std::atomic_bool &s) : stop(s)
    {
        socket.setProxy(QNetworkProxy::NoProxy);
        auto tls = socket.sslConfiguration();
        tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        socket.setSslConfiguration(tls);
        socket.setMaxAllowedIncomingMessageSize(65536);
        socket.setOutgoingFrameSize(4096);

        QObject::connect(&socket, &QWebSocket::stateChanged, &events, &QEventLoop::quit);
        QObject::connect(&socket, &QWebSocket::bytesWritten, &events, &QEventLoop::quit);
        QObject::connect(&socket, &QWebSocket::errorOccurred, &events, [this] {
            failed = true;
            events.quit();
        });
        wakeup.setSingleShot(true);
        wakeup.setTimerType(Qt::PreciseTimer);
        QObject::connect(&wakeup, &QTimer::timeout, &events, &QEventLoop::quit);
    }

    ~Impl() { socket.abort(); }

    bool connected() const
    {
        return !failed && transport && socket.state() == QAbstractSocket::ConnectedState;
    }

    template <class Done>
    bool waitUntil(Done done, std::chrono::milliseconds timeout, bool closing = false)
    {
        QDeadlineTimer deadline(timeout, Qt::PreciseTimer);
        while (!done() && !failed && (closing || !stop.load()) && !deadline.hasExpired()) {
            // The OBS stop flag is set from another thread without a Qt signal.
            wakeup.start(10ms);
            events.exec();
            wakeup.stop();
        }
        return done() && !failed && (closing || !stop.load());
    }
};
Socket::Socket(const std::atomic_bool &s) : impl(std::make_unique<Impl>(s)) {}
Socket::~Socket() = default;
void Socket::connect(const QUrl &url)
{
    auto &p = *impl;
    if (url.scheme() != "wss" || p.stop.load())
        throw std::runtime_error("WSS 接続に失敗しました。");
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", UserAgent);
    p.socket.open(request);
    // QWebSocket owns the TLS socket. Its own bytesToWrite() only counts plaintext.
    p.transport = p.socket.findChild<QSslSocket *>(Qt::FindDirectChildrenOnly);
    if (!p.transport || !p.waitUntil([&] { return p.connected(); }, 8s))
        throw std::runtime_error("WSS 接続に失敗しました。");
}
void Socket::poll()
{
    impl->events.processEvents();
    if (!impl->connected())
        throw std::runtime_error("配信ソケットが切断されました。");
}
void Socket::send(const QByteArray &bytes)
{
    auto &p = *impl;
    const auto writeFinished = [&] {
        return !p.connected() || (p.socket.bytesToWrite() == 0 && p.transport->encryptedBytesToWrite() == 0);
    };
    if (p.stop.load() || !p.connected() || p.socket.sendBinaryMessage(bytes) != bytes.size() ||
        !p.waitUntil(writeFinished, 8s) || !p.connected())
        throw std::runtime_error("WSS 送信に失敗しました。");
}
void Socket::close()
{
    auto &p = *impl;
    p.socket.close();
    if (!p.waitUntil([&] { return p.socket.state() == QAbstractSocket::UnconnectedState; }, 500ms, true))
        p.socket.abort();
}
} // namespace mr
