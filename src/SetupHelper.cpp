#include "SetupHelper.h"

#include <QByteArray>
#include <QJsonDocument>

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace ptouch {
namespace {

QString socketPath() { return qEnvironmentVariable("PTOUCH_SETUP_HELPER"); }

QJsonObject failure(const QString &message)
{
    return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
}

} // namespace

bool setupHelperEnabled() { return !socketPath().isEmpty(); }

QJsonObject setupHelperRequest(const QJsonObject &request, int timeoutMs)
{
    const QByteArray path = socketPath().toLocal8Bit();
    sockaddr_un addr{};
    if (path.isEmpty() || path.size() >= int(sizeof(addr.sun_path)))
        return failure(QStringLiteral("PTOUCH_SETUP_HELPER is not a usable socket path"));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.constData(), size_t(path.size()));

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return failure(QString::fromLocal8Bit(std::strerror(errno)));
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        const QString reason = QString::fromLocal8Bit(std::strerror(errno));
        ::close(fd);
        return failure(QStringLiteral("setup helper not reachable (%1)").arg(reason));
    }

    QByteArray out = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    for (qsizetype sent = 0; sent < out.size();) {
        const ssize_t n = ::send(fd, out.constData() + sent, size_t(out.size() - sent), MSG_NOSIGNAL);
        if (n <= 0) {
            ::close(fd);
            return failure(QStringLiteral("setup helper closed the connection"));
        }
        sent += n;
    }

    QByteArray in;
    while (!in.endsWith('\n') && in.size() < 1024 * 1024) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, timeoutMs) <= 0) {
            ::close(fd);
            return failure(QStringLiteral("setup helper did not answer in time"));
        }
        char buf[4096];
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
            break;
        in.append(buf, n);
    }
    ::close(fd);
    const QJsonDocument reply = QJsonDocument::fromJson(in.trimmed());
    if (!reply.isObject())
        return failure(QStringLiteral("setup helper sent no answer"));
    return reply.object();
}

} // namespace ptouch
