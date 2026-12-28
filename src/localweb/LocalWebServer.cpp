#include "LocalWebServer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QPointer>
#include "SecureRandom.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <memory>
#include <utility>

namespace kl {
namespace {

constexpr int MaxConnections = 16;
constexpr int ConnectionTimeoutMs = 5000;
constexpr int MaxHeaderBytes = 16 * 1024;
constexpr int MaxBodyBytes = 1024 * 1024;
constexpr int MaxUploadBytes = 2 * 1024 * 1024;
constexpr int MaxAvatarBodyBytes = 4 * 1024 * 1024;
constexpr int MaxEncodedFileNameBytes = 4096;
constexpr int MaxRevisionBytes = 32;
constexpr int MaxAssetBytes = 16 * 1024 * 1024;

const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    default: return status >= 500 ? "Internal Server Error" : (status >= 400 ? "Request Failed" : "OK");
    }
}

void reply(QTcpSocket *socket, int status, const QByteArray &mime, const QByteArray &body)
{
    QByteArray headers = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason(status) + "\r\n";
    headers += "Content-Type: " + mime + "\r\nContent-Length: " + QByteArray::number(body.size());
    headers += "\r\nConnection: close\r\nCache-Control: no-store\r\n"
               "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
               "Referrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\n"
               "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; "
               "img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; "
               "base-uri 'none'; form-action 'none'\r\n\r\n";
    socket->write(headers);
    socket->write(body);
    socket->disconnectFromHost();
}

void replyNoContent(QTcpSocket *socket)
{
    // RFC 7230 3.3.2：204 不得携带 Content-Length 或消息体；保留全部安全头。
    QByteArray headers = "HTTP/1.1 204 No Content\r\nConnection: close\r\nCache-Control: no-store\r\n"
               "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
               "Referrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\n"
               "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; "
               "img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; "
               "base-uri 'none'; form-action 'none'\r\n\r\n";
    socket->write(headers);
    socket->disconnectFromHost();
}

void replyJson(QTcpSocket *socket, int status, QJsonObject body = {})
{
    if (status == 204) return replyNoContent(socket);
    if (status < 200 || (status >= 300 && status < 400) || status >= 600) status = 500;
    // Only the application can supply public validation/conflict details. Never
    // reflect request bytes, private server errors, or filesystem diagnostics.
    if (status >= 500 || (status >= 400 && !body.contains(QStringLiteral("error")))) {
        body = {{QStringLiteral("error"), QString::fromLatin1(reason(status))}};
    }
    reply(socket, status, "application/json; charset=utf-8", QJsonDocument(body).toJson(QJsonDocument::Compact));
}

// Root is canonicalized at startup. Require the file itself and every parent
// below root to match that exact path (no aliases through symlinks).
QString assetFile(const QString &root, const QByteArray &path)
{
    const QString file = QDir(root).filePath(QString::fromLatin1(path.mid(1)));
    const QFileInfo info(file);
    if (!info.isFile() || !info.isReadable() || info.isSymLink() || info.canonicalFilePath() != file
        || info.size() > MaxAssetBytes) return {};
    return file;
}

void serveAsset(QTcpSocket *socket, const QString &root, QByteArray path)
{
    if (path == "/") path = "/index.html";
    QByteArray mime;
    if (path == "/index.html") {
        mime = "text/html; charset=utf-8";
    } else if (path.startsWith("/assets/")) {
        static const QHash<QByteArray, QByteArray> types = {
            {"js", "text/javascript; charset=utf-8"}, {"css", "text/css; charset=utf-8"},
            {"svg", "image/svg+xml"}, {"png", "image/png"}, {"webp", "image/webp"},
            {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"woff2", "font/woff2"},
            {"woff", "font/woff"}, {"ttf", "font/ttf"}
        };
        mime = types.value(path.mid(path.lastIndexOf('.') + 1));
    }
    if (mime.isEmpty()) return replyJson(socket, 404);
    const QString fileName = assetFile(root, path);
    if (fileName.isEmpty()) return replyJson(socket, 404);
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) return replyJson(socket, 404);
    const qint64 size = file.size();
    if (size < 0 || size > MaxAssetBytes) return replyJson(socket, 404);
    const QByteArray bytes = file.read(size);
    if (bytes.size() != size) return replyJson(socket, 500);
    reply(socket, 200, mime, bytes);
}

bool alphaNumeric(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool validUuid(const QByteArray &id)
{
    if (id.size() != 36) return false;
    for (int i = 0; i < id.size(); ++i) {
        const char c = id.at(i);
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

bool isUploadRoute(const QByteArray &method, const QByteArray &path)
{
    if (method != "POST") return false;
    const QByteArray prefix = "/api/v1/tasks/";
    if (!path.startsWith(prefix)) return false;
    const QByteArray rest = path.mid(prefix.size());
    const int slash = rest.indexOf('/');
    if (slash < 0 || !validUuid(rest.left(slash))) return false;
    return rest.mid(slash + 1) == "attachments";
}

bool isAvatarPath(const QByteArray &path)
{
    return path == "/api/v1/profile/avatar";
}

bool validPath(const QByteArray &path)
{
    // Vite asset names and API identifiers need no URL decoding. In particular
    // never normalize a malformed path into an API route or a filesystem path.
    if (!path.startsWith('/') || path.contains("//") || path.contains("/.")
        || path.contains("..") || path.contains("./") || path.endsWith('.')) return false;
    for (char c : path) {
        if (!alphaNumeric(c) && c != '-' && c != '_' && c != '.' && c != '/') return false;
    }
    return true;
}

} // namespace

// Qt 5.12 has no public HTTP server parser. Accept only the browser subset we
// actually use: one HTTP/1.1 origin-form request, no folding, upgrades, chunks
// or pipelining. A partial read returns 0, a complete request an HTTP status.
struct LocalWebServer::Request {
    QByteArray method;
    QByteArray path;
    QByteArray bytes;
    QByteArray encodedFileName;
    QByteArray revision;
    QByteArray contentType;
    QByteArray authenticatedSession;
    qint64 length = -1;
    bool upload = false;
    bool avatar = false;
    bool handled = false;

    bool isApi() const { return path.startsWith("/api/v1/") && path.size() > 8; }

    int parseHead(const QByteArray &head, const QByteArray &host, const QByteArray &token)
    {
        if (head.count('\n') > 64) return 431;
        auto lines = head.split('\n');
        for (auto &line : lines) {
            if (!line.endsWith('\r')) return 400;
            line.chop(1);
            for (char c : line) if (c < ' ' || c > '~') return 400;
        }
        const auto first = lines.takeFirst().split(' ');
        if (first.size() != 3 || first.at(2) != "HTTP/1.1") return 400;
        method = first.at(0);
        const QByteArray target = first.at(1);
        if (target.size() > 2048 || target.contains('#')) return 400;
        const int query = target.indexOf('?');
        path = query < 0 ? target : target.left(query);
        if (!validPath(path)) return 400;
        const bool uploadRoute = isUploadRoute(method, path);
        const bool avatarRoute = isAvatarPath(path);

        QHash<QByteArray, QByteArray> headers;
        for (const auto &line : lines) {
            const int colon = line.indexOf(':');
            if (colon <= 0) return 400;
            const QByteArray key = line.left(colon).toLower();
            for (char c : key) if (!alphaNumeric(c) && c != '-') return 400;
            if (headers.contains(key)) return 400;
            headers.insert(key, line.mid(colon + 1).trimmed());
        }
        if (headers.contains("transfer-encoding") || headers.contains("content-encoding")
            || headers.contains("upgrade") || headers.contains("expect")) return 400;
        if (headers.value("host") != host) return 403;
        const bool write = method != "GET";
        if (write && (!isApi() || (method != "POST" && method != "PATCH"
                                   && method != "PUT" && method != "DELETE"))) return 405;
        if (avatarRoute && method != "GET" && method != "PUT" && method != "DELETE") return 405;
        // Same-origin GETs commonly omit Origin; writes must always supply it.
        if ((write || headers.contains("origin")) && headers.value("origin") != "http://" + host) return 403;
        const auto site = headers.value("sec-fetch-site");
        if (!site.isEmpty() && site != "same-origin" && site != "none") return 403;
        if (isApi() && token.size() == 64
            && headers.value("authorization") == "Bearer " + token)
            authenticatedSession = token;

        length = 0;
        const QByteArray size = headers.value("content-length", "0");
        if (size.isEmpty()) return 400;
        const qint64 limit = uploadRoute ? MaxUploadBytes : (avatarRoute ? MaxAvatarBodyBytes : MaxBodyBytes);
        for (char c : size) {
            if (c < '0' || c > '9') return 400;
            const int digit = c - '0';
            if (length > (limit - digit) / 10) return 413;
            length = length * 10 + digit;
        }
        if (!write && length) return 400;
        if (uploadRoute) {
            // Unlike JSON APIs, only this exact route accepts raw octets.
            if (!length) return 400;
            const auto type = headers.value("content-type").toLower().split(';');
            if (type.size() != 1 || type.first().trimmed() != "application/octet-stream") return 415;
            // Metadata stays encoded/raw here; the business layer validates it.
            const QByteArray name = headers.value("x-kylinmemo-file-name");
            const QByteArray rev = headers.value("x-kylinmemo-revision");
            if (name.isEmpty() || name.size() > MaxEncodedFileNameBytes
                || rev.isEmpty() || rev.size() > MaxRevisionBytes) return 400;
            upload = true;
            encodedFileName = name;
            revision = rev;
            return 200;
        }
        if (avatarRoute) {
            // 头像精确路由：GET/DELETE 无请求体；PUT 仅收许可 MIME 的原始字节（非 JSON）。
            // 在进入 m_handler / m_uploadHandler 之前独立分派，不触发外层便签 flush。
            if (method == "GET" || method == "DELETE") {
                if (length) return 400;
                avatar = true;
                return 200;
            }
            if (!length) return 400;
            const auto type = headers.value("content-type").toLower().split(';');
            if (type.size() != 1) return 415;
            const QByteArray mimeType = type.first().trimmed();
            if (mimeType != "image/png" && mimeType != "image/jpeg" && mimeType != "image/webp") return 415;
            contentType = mimeType;
            avatar = true;
            return 200;
        }
        if (write && !length && method != "DELETE") return 400;
        if (length) {
            const auto type = headers.value("content-type").toLower().split(';');
            if (type.first().trimmed() != "application/json" || type.size() > 2
                || (type.size() == 2 && type.last().trimmed() != "charset=utf-8")) return 415;
        }
        return 200;
    }

    int read(QTcpSocket *socket, const QByteArray &host, const QByteArray &token)
    {
        const int oldSize = bytes.size();
        bytes.append(socket->readAll()); // socket read buffer is capped at MaxHeaderBytes
        if (length < 0) {
            const int end = bytes.indexOf("\r\n\r\n", qMax(0, oldSize - 3));
            if (end < 0) return bytes.size() >= MaxHeaderBytes ? 431 : 0;
            if (end + 4 > MaxHeaderBytes) return 431;
            const int status = parseHead(bytes.left(end + 1), host, token);
            if (status != 200) return status;
            bytes.remove(0, end + 4);
        }
        if (qint64(bytes.size()) > length) return 400;
        if (qint64(bytes.size()) < length) return 0;
        // Finish reading the bounded frame before replying: closing with an
        // outstanding upload can reset the socket instead of delivering 401.
        // A restore may also have invalidated the session since parseHead.
        if (isApi() && (authenticatedSession.isEmpty() || authenticatedSession != token)) return 401;
        return 200;
    }
};

LocalWebServer::LocalWebServer(QObject *parent)
    : QObject(parent), m_listener(new QTcpServer(this))
{
    m_listener->setProxy(QNetworkProxy::NoProxy);
    m_listener->setMaxPendingConnections(MaxConnections);
    connect(m_listener, &QTcpServer::newConnection, this, &LocalWebServer::acceptConnections);
}

bool LocalWebServer::isBrowserPortAllowed(quint16 port)
{
    // Chromium's restricted TCP ports also apply to loopback HTTP URLs.
    static const quint16 blocked[] = {
        1, 7, 9, 11, 13, 15, 17, 19, 20, 21, 22, 23, 25, 37, 42, 43, 53, 69, 77, 79, 87, 95,
        101, 102, 103, 104, 109, 110, 111, 113, 115, 117, 119, 123, 135, 137, 139, 143, 161, 179,
        389, 427, 465, 512, 513, 514, 515, 526, 530, 531, 532, 540, 548, 554, 556, 563, 587, 601,
        636, 989, 990, 993, 995, 1719, 1720, 1723, 2049, 3659, 4045, 5060, 5061, 6000, 6566,
        6665, 6666, 6667, 6668, 6669, 6697, 10080,
    };
    if (!port) return false;
    for (const quint16 value : blocked) if (port == value) return false;
    return true;
}

bool LocalWebServer::start(const QString &webRoot, QString *error)
{
    if (error) error->clear();
    if (m_listener->isListening()) {
        if (error) *error = QStringLiteral("本地网页服务已启动");
        return false;
    }
    const QString root = QFileInfo(webRoot).canonicalFilePath();
    if (webRoot.isEmpty() || root.isEmpty() || assetFile(root, "/index.html").isEmpty()) {
        if (error) *error = QStringLiteral("本地网页资源缺失或不可读");
        return false;
    }
    bool listening = false;
    for (int attempt = 0; attempt < 64; ++attempt) {
        if (!m_listener->listen(QHostAddress::LocalHost, 0)) {
            if (error) *error = QStringLiteral("无法启动本地网页服务");
            return false;
        }
        if (isBrowserPortAllowed(m_listener->serverPort())) {
            listening = true;
            break;
        }
        m_listener->close();
    }
    if (!listening) {
        if (error) *error = QStringLiteral("无法分配浏览器可访问的本地端口");
        return false;
    }
    rotateSession();
    if (m_token.size() != 64) {
        m_listener->close();
        if (error) *error = QStringLiteral("无法生成会话随机数");
        return false;
    }
    m_host = "127.0.0.1:" + QByteArray::number(m_listener->serverPort());
    m_webRoot = root;
    return true;
}

void LocalWebServer::rotateSession()
{
    const QByteArray randomBytes = kl::secureRandomBytes(32);
    m_token = randomBytes.size() == 32 ? randomBytes.toHex() : QByteArray();
}

QUrl LocalWebServer::launchUrl(const QString &taskId) const
{
    if (!m_listener->isListening() || m_token.size() != 64) return {};
    QByteArray url = "http://" + m_host + "/#token=" + m_token;
    if (!taskId.isEmpty()) url += "&task=" + QUrl::toPercentEncoding(taskId);
    return QUrl::fromEncoded(url);
}

void LocalWebServer::setHandler(Handler handler)
{
    m_handler = std::move(handler);
}

void LocalWebServer::setUploadHandler(UploadHandler handler)
{
    m_uploadHandler = std::move(handler);
}

void LocalWebServer::setBinaryHandler(BinaryHandler handler)
{
    m_binaryHandler = std::move(handler);
}

void LocalWebServer::setWriteGate(WriteGate gate)
{
    m_writeGate = std::move(gate);
}

void LocalWebServer::acceptConnections()
{
    while (QTcpSocket *socket = m_listener->nextPendingConnection()) {
        if (m_connections >= MaxConnections || socket->peerAddress() != QHostAddress::LocalHost) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        ++m_connections;
        connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            --m_connections;
            socket->deleteLater();
        });
        socket->setReadBufferSize(MaxHeaderBytes);
        // An absolute deadline covers partial headers, slow bodies and readers
        // that never drain the response. Receiving bytes does not renew it.
        auto *deadline = new QTimer(socket);
        deadline->setSingleShot(true);
        connect(deadline, &QTimer::timeout, socket, &QTcpSocket::abort);
        deadline->start(ConnectionTimeoutMs);

        const auto request = std::make_shared<Request>();
        const auto receive = [this, socket, request]() {
            if (request->handled) return;
            const int status = request->read(socket, m_host, m_token);
            if (!status) return;
            request->handled = true;
            if (status != 200) return replyJson(socket, status);
            dispatch(socket, *request);
        };
        connect(socket, &QTcpSocket::readyRead, this, receive);
        if (socket->bytesAvailable()) receive();
    }
}

void LocalWebServer::dispatch(QTcpSocket *socket, const Request &request)
{
    if (request.isApi() && m_writeGate && !m_writeGate(request.method, QString::fromLatin1(request.path)))
        return replyJson(socket, 409, {{QStringLiteral("error"), QStringLiteral("应用正在准备更新，请稍后重试。")}});
    if (request.avatar) {
        if (!m_binaryHandler) return replyJson(socket, 503);
        QPointer<QTcpSocket> client(socket);
        QByteArray mime;
        int status = 200;
        const QByteArray result = m_binaryHandler(request.method, request.contentType, request.bytes,
                                                  &mime, &status);
        if (!client || client->state() != QAbstractSocket::ConnectedState) return;
        if (status == 204) return replyNoContent(client);
        if (status == 200 && mime == "image/png") {
            if (result.isEmpty()) return replyJson(client, 500);
            return reply(client, 200, "image/png", result);
        }
        QJsonObject jsonBody;
        if (!result.isEmpty()) {
            const auto doc = QJsonDocument::fromJson(result);
            if (doc.isObject()) jsonBody = doc.object();
        }
        return replyJson(client, status, jsonBody);
    }
    if (!request.isApi()) return serveAsset(socket, m_webRoot, request.path);
    if (request.upload) {
        if (!m_uploadHandler) return replyJson(socket, 503);
        QPointer<QTcpSocket> client(socket);
        int status = 200;
        const auto result = m_uploadHandler(QString::fromLatin1(request.path), request.bytes,
                                            request.encodedFileName, request.revision, &status);
        if (client && client->state() == QAbstractSocket::ConnectedState) replyJson(client, status, result);
        return;
    }
    QJsonObject body;
    if (!request.bytes.isEmpty()) {
        const auto doc = QJsonDocument::fromJson(request.bytes);
        if (!doc.isObject()) return replyJson(socket, 400);
        body = doc.object();
    }
    if (!m_handler) return replyJson(socket, 503);
    QPointer<QTcpSocket> client(socket);
    int status = 200;
    const auto result = m_handler(request.method, QString::fromLatin1(request.path), body, &status);
    if (client && client->state() == QAbstractSocket::ConnectedState) replyJson(client, status, result);
}

} // namespace kl
