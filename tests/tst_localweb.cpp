#include <QtTest/QtTest>

#include "localweb/LocalWebServer.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>

using namespace kl;

namespace {

bool putFile(const QString &name, const QByteArray &data)
{
    QFile file(name);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray bodyOf(const QByteArray &response)
{
    return response.mid(response.indexOf("\r\n\r\n") + 4);
}

QByteArray headerOf(const QByteArray &response, const QByteArray &name)
{
    const QByteArray head = response.left(response.indexOf("\r\n\r\n"));
    for (const QByteArray &line : head.split('\n')) {
        const int colon = line.indexOf(':');
        if (colon > 0 && line.left(colon).toLower() == name.toLower())
            return line.mid(colon + 1).trimmed();
    }
    return {};
}

int statusOf(const QByteArray &response)
{
    return response.mid(9, 3).toInt();
}

QByteArray syntheticBytes()
{
    QByteArray bytes("PK\x03\x04", 4);
    bytes += '\0';
    bytes += "{\"title\":\"x\",\"text\":\"\\r\\n\"}\r\n";
    bytes += '\0';
    bytes += "\r\n\r\n";
    bytes += QByteArray("\xff\x80\x7f\x01", 4);
    return bytes;
}

} // namespace

class LocalWebTest : public QObject
{
    Q_OBJECT
    QTemporaryDir dir;
    LocalWebServer server;
    quint16 port = 0;
    QByteArray host, auth, origin;
    int calls = 0;
    int uploadCalls = 0;
    QByteArray method;
    QString path;
    QJsonObject body;
    QString uploadPath;
    QByteArray uploadBody, uploadEncodedFileName, uploadRevision;

    // Drive both endpoints on the test event loop. Raw requests let us exercise
    // fragmented frames and rejected headers without client-side normalization.
    QByteArray exchange(const QByteArray &first, const QByteArray &rest = {}, int timeoutMs = 2500)
    {
        QEventLoop loop;
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        connect(&socket, &QTcpSocket::connected, &loop, [&]() {
            socket.write(first);
            if (!rest.isEmpty()) QTimer::singleShot(10, &socket, [&]() { socket.write(rest); });
        });
        connect(&socket, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
        socket.connectToHost(QHostAddress::LocalHost, port);
        loop.exec();
        return socket.readAll();
    }

    QByteArray head(const QByteArray &verb, const QByteArray &target) const
    {
        return verb + ' ' + target + " HTTP/1.1\r\nHost: " + host + "\r\n";
    }

    QByteArray get(const QByteArray &target, const QByteArray &headers = {})
    {
        return exchange(head("GET", target) + headers + "\r\n");
    }

    QByteArray json(const QByteArray &data) const
    {
        return "Content-Type: application/json; charset=UTF-8\r\nContent-Length: "
            + QByteArray::number(data.size()) + "\r\n\r\n" + data;
    }

    QByteArray uploadFrame(const QByteArray &target, const QByteArray &data,
                           const QByteArray &fileName = QByteArray("5rWL6K+VLnR4dA=="),
                           const QByteArray &revision = QByteArray("42"),
                           const QByteArray &type = QByteArray("application/octet-stream")) const
    {
        return head("POST", target) + origin + auth
            + "Content-Type: " + type + "\r\nContent-Length: " + QByteArray::number(data.size())
            + "\r\nX-KylinMemo-File-Name: " + fileName
            + "\r\nX-KylinMemo-Revision: " + revision + "\r\n\r\n" + data;
    }

    QByteArray avatarPutFrame(const QByteArray &data,
                              const QByteArray &type = QByteArray("image/png")) const
    {
        return head("PUT", "/api/v1/profile/avatar") + origin + auth
            + "Content-Type: " + type + "\r\nContent-Length: " + QByteArray::number(data.size())
            + "\r\n\r\n" + data;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        const auto root = QDir(dir.path()).filePath("dist");
        QVERIFY(QDir().mkpath(root + "/assets"));
        QString error;
        QVERIFY(!server.start(root, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(server.launchUrl().isEmpty());
        QVERIFY(putFile(root + "/index.html", "<p>App</p>"));
        QVERIFY(putFile(root + "/assets/app-1.js", "export default 1"));
        QVERIFY(putFile(root + "/assets/app.css", "body{}"));
        QVERIFY(putFile(root + "/assets/app.js.map", "private"));
        QVERIFY(putFile(root + "/assets/data.db", "private"));
        QVERIFY(putFile(root + "/other.js", "private"));
        QVERIFY(QDir().mkpath(root + "/profile"));
        QVERIFY(putFile(root + "/profile/avatar.png", "STATIC_DECOY_MUST_NEVER_BE_SERVED"));
        QVERIFY(putFile(QDir(dir.path()).filePath("secret.js"), "private"));
#ifdef Q_OS_UNIX
        QVERIFY(QFile::link(QDir(dir.path()).filePath("secret.js"), root + "/assets/link.js"));
        QVERIFY(QFile::link(dir.path(), root + "/assets/linked"));
#endif
        QVERIFY2(server.start(root, &error), qPrintable(error));
        QVERIFY(error.isEmpty());
        const auto launch = server.launchUrl();
        QCOMPARE(launch.scheme(), QStringLiteral("http"));
        QCOMPARE(launch.host(), QStringLiteral("127.0.0.1"));
        QVERIFY(launch.port() > 0);
        QVERIFY(LocalWebServer::isBrowserPortAllowed(quint16(launch.port())));
        QVERIFY(!LocalWebServer::isBrowserPortAllowed(0));
        QVERIFY(!LocalWebServer::isBrowserPortAllowed(5060));
        QVERIFY(!LocalWebServer::isBrowserPortAllowed(6000));
        QVERIFY(!LocalWebServer::isBrowserPortAllowed(6665));
        QVERIFY(!LocalWebServer::isBrowserPortAllowed(10080));
        QVERIFY(LocalWebServer::isBrowserPortAllowed(8080));
        QVERIFY(LocalWebServer::isBrowserPortAllowed(32768));
        port = quint16(launch.port());
        host = launch.authority().toLatin1();
        origin = "Origin: http://" + host + "\r\n";
        const auto token = QUrlQuery(launch.fragment()).queryItemValue("token").toLatin1();
        QVERIFY(token.size() >= 32);
        auth = "Authorization: Bearer " + token + "\r\n";
    }

    void init()
    {
        server.setBinaryHandler({});
        server.setWriteGate({});
        calls = 0;
        uploadCalls = 0;
        uploadPath.clear();
        uploadBody.clear();
        uploadEncodedFileName.clear();
        uploadRevision.clear();
        server.setHandler([this](const QByteArray &verb, const QString &url, const QJsonObject &data, int *) {
            ++calls;
            method = verb;
            path = url;
            body = data;
            return QJsonObject{{"ok", true}};
        });
        server.setUploadHandler([this](const QString &url, const QByteArray &data,
                                       const QByteArray &encodedFileName, const QByteArray &revision,
                                       int *status) {
            ++uploadCalls;
            uploadPath = url;
            uploadBody = data;
            uploadEncodedFileName = encodedFileName;
            uploadRevision = revision;
            if (status) *status = 201;
            return QJsonObject{{"ok", true}};
        });
    }

    void sessionAndLaunch()
    {
        const auto id = QStringLiteral("任务 +&task=other#%");
        const auto launch = server.launchUrl(id);
        QVERIFY(!launch.hasQuery());
        QCOMPARE(launch.path(), QStringLiteral("/"));
        const QUrlQuery fragment(launch.fragment(QUrl::FullyEncoded));
        QCOMPARE(fragment.queryItems().size(), 2);
        QCOMPARE(fragment.queryItemValue("task", QUrl::FullyDecoded), id);
        QCOMPARE(fragment.queryItemValue("token"), QUrlQuery(server.launchUrl().fragment()).queryItemValue("token"));
        LocalWebServer other;
        QVERIFY(other.start(QDir(dir.path()).filePath("dist")));
        const auto stale = QUrlQuery(other.launchUrl().fragment()).queryItemValue("token").toLatin1();
        QCOMPARE(statusOf(get("/api/v1/tasks", "Authorization: Bearer " + stale + "\r\n")), 401);
        QCOMPARE(calls, 0);
    }

    void staticAssets()
    {
        const auto root = get("/");
        QCOMPARE(statusOf(root), 200);
        QCOMPARE(bodyOf(root), QByteArray("<p>App</p>"));
        QVERIFY(root.contains("Content-Security-Policy: default-src 'none'"));
        QVERIFY(root.contains("frame-ancestors 'none'"));
        QVERIFY(root.contains("X-Content-Type-Options: nosniff"));
        QVERIFY(root.contains("Cache-Control: no-store"));
        QVERIFY(!root.contains("Set-Cookie:"));
        QVERIFY(!root.contains("Access-Control-Allow-Origin"));
        const auto script = get("/assets/app-1.js?v=1");
        QVERIFY(script.contains("Content-Type: text/javascript"));
        QCOMPARE(bodyOf(script), QByteArray("export default 1"));
        QVERIFY(get("/assets/app.css", origin).contains("Content-Type: text/css"));
        const QList<QByteArray> denied = {
            "/other.js", "/assets/data.db", "/assets/app.js.map", "/assets/../other.js",
            "/assets/%2e%2e/other.js", "/assets/..\\other.js", "//assets/app-1.js",
            "/assets/link.js", "/assets/linked/secret.js", "/index.html#x", "/api/v1/../tasks",
            "http://127.0.0.1/", "/api/v1/tasks/%2f", "/assets/.hidden.js", "/assets/app-1.js:other.js"
        };
        for (const auto &target : denied) {
            const auto response = get(target, auth);
            QVERIFY2(statusOf(response) >= 400, target.constData());
            QVERIFY(!response.contains("private"));
            QVERIFY(!response.contains(dir.path().toUtf8()));
        }
        QCOMPARE(calls, 0);
    }

    void accessChecks()
    {
        const QByteArray api = "/api/v1/tasks";
        const auto token = QUrlQuery(server.launchUrl().fragment()).queryItemValue("token").toLatin1();
        QCOMPARE(statusOf(get(api)), 401);
        QCOMPARE(statusOf(get(api + "?token=" + token, "Cookie: token=" + token + "\r\n")), 401);
        QCOMPARE(statusOf(get(api, auth + "Origin: null\r\n")), 403);
        QCOMPARE(statusOf(get(api, auth + "Origin: http://localhost\r\n")), 403);
        QCOMPARE(statusOf(get(api, auth + "Sec-Fetch-Site: cross-site\r\n")), 403);
        QCOMPARE(statusOf(get("/", "Origin: http://localhost\r\n")), 403);
        QCOMPARE(statusOf(exchange("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")), 403);
        QCOMPARE(statusOf(exchange("GET / HTTP/1.1\r\n\r\n")), 403);
        QCOMPARE(statusOf(get(api, auth + "hOsT: " + host + "\r\n")), 400);
        QCOMPARE(statusOf(get(api, auth + auth)), 400);
        const auto write = head("POST", api) + auth;
        QCOMPARE(statusOf(exchange(write + json("{}"))), 403);
        QCOMPARE(statusOf(exchange(write + "Origin: null\r\n" + json("{}"))), 403);
        QCOMPARE(statusOf(exchange(write + origin + origin + json("{}"))), 400);
        QCOMPARE(statusOf(exchange(head("OPTIONS", api) + origin + "\r\n")), 405);
        QCOMPARE(calls, 0);
    }

    void dispatchAndFragmentation()
    {
        const auto read = get("/api/v1/tasks?since=1", auth);
        QCOMPARE(statusOf(read), 200);
        QCOMPARE(bodyOf(read), QByteArray("{\"ok\":true}"));
        QCOMPARE(method, QByteArray("GET"));
        QCOMPARE(path, QStringLiteral("/api/v1/tasks"));
        QVERIFY(body.isEmpty());
        const auto text = QStringLiteral("新任务");
        const auto data = json(QByteArray("{\"title\":\"") + text.toUtf8() + "\"}");
        const auto post = head("POST", "/api/v1/tasks") + auth + origin;
        QCOMPARE(statusOf(exchange(post + data.left(data.size() - 3), data.right(3))), 200);
        QCOMPARE(body.value("title").toString(), text);
        const auto update = head("PUT", "/api/v1/tasks/a-b/desktop-note") + origin + auth;
        QCOMPARE(statusOf(exchange(update + "Content-T", json("{}").mid(9))), 200);
        QCOMPARE(method, QByteArray("PUT"));
        QCOMPARE(path, QStringLiteral("/api/v1/tasks/a-b/desktop-note"));
        QCOMPARE(calls, 3);
    }

    void malformedAndOversized()
    {
        const auto post = head("PATCH", "/api/v1/tasks/a") + auth + origin;
        QCOMPARE(statusOf(exchange(post + json("[1]"))), 400);
        QCOMPARE(statusOf(exchange(post + json("{"))), 400);
        QCOMPARE(statusOf(exchange(post + "Content-Length: 2\r\n\r\n{}")), 415);
        QCOMPARE(statusOf(exchange(post + "Content-Length: -1\r\n\r\n")), 400);
        QCOMPARE(statusOf(exchange(post + "Content-Length: 2\r\n" + json("{}"))), 400);
        QCOMPARE(statusOf(exchange(post + "Transfer-Encoding: chunked\r\n" + json("{}"))), 400);
        QCOMPARE(statusOf(exchange(post + " bad: folded\r\n" + json("{}"))), 400);
        const auto prefix = post + "X: ";
        QCOMPARE(statusOf(exchange(prefix + QByteArray(16384 - prefix.size(), 'x'))), 431);
        QCOMPARE(statusOf(exchange(post + "Content-Length: 9999999999999\r\n\r\n")), 413);
        QCOMPARE(calls, 0);
        QCOMPARE(statusOf(exchange(post + json("{\"x\":\"" + QByteArray(50000, 'a') + "\"}"))), 200);
        QCOMPARE(calls, 1);
        QCOMPARE(body.value("x").toString().size(), 50000);
    }

    void errors()
    {
        server.setHandler({});
        QCOMPARE(statusOf(get("/api/v1/tasks", auth)), 503);
        server.setHandler([](const QByteArray &, const QString &, const QJsonObject &, int *status) {
            *status = 409;
            return QJsonObject{{"error", "stale"}};
        });
        const auto conflict = get("/api/v1/tasks", auth);
        QCOMPARE(statusOf(conflict), 409);
        QCOMPARE(bodyOf(conflict), QByteArray("{\"error\":\"stale\"}"));
        server.setHandler([](const QByteArray &, const QString &, const QJsonObject &, int *status) {
            *status = 500;
            return QJsonObject{{"error", "private"}};
        });
        const auto failure = get("/api/v1/tasks", auth);
        QCOMPARE(statusOf(failure), 500);
        QVERIFY(QJsonDocument::fromJson(bodyOf(failure)).object().contains("error"));
        QVERIFY(!failure.contains("private"));
    }

    void rotateWhileReceivingBody()
    {
        const auto api = QByteArray("/api/v1/tasks");
        const auto data = head("POST", api) + origin + auth + json("{}");
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
        socket.write(data.left(data.size() - 1));
        QTRY_COMPARE(socket.bytesToWrite(), qint64(0));
        QTest::qWait(30);
        server.rotateSession();
        socket.write(data.right(1));
        QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(statusOf(socket.readAll()), 401);
        QCOMPARE(statusOf(get(api, auth)), 401);
        QCOMPARE(statusOf(exchange(data.left(data.size() - 1), data.right(1))), 401);
        QCOMPARE(calls, 0);
        auth = "Authorization: Bearer " + QUrlQuery(server.launchUrl().fragment()).queryItemValue("token").toLatin1() + "\r\n";
        QCOMPARE(statusOf(get(api, auth)), 200);
        QCOMPARE(calls, 1);
    }

    void uploadRoundTrip()
    {
        const QByteArray target = "/api/v1/tasks/11111111-2222-3333-4444-555555555555/attachments";
        const QByteArray raw = syntheticBytes();
        QVERIFY(raw.contains('\0'));
        QVERIFY(raw.contains("\r\n"));
        QCOMPARE(raw.left(4), QByteArray("PK\x03\x04", 4));
        const QByteArray name = "5rWL6K+VLnR4dA==";
        const QByteArray rev = "42";
        const QByteArray frame = uploadFrame(target, raw, name, rev);
        const int headerSize = frame.size() - raw.size();
        const int cut = headerSize + 7;
        QVERIFY(cut > headerSize && cut < frame.size());
        const auto response = exchange(frame.left(cut), frame.mid(cut));
        QCOMPARE(statusOf(response), 201);
        QVERIFY(response.contains("Content-Security-Policy: default-src 'none'"));
        QVERIFY(response.contains("X-Content-Type-Options: nosniff"));
        QVERIFY(response.contains("Cache-Control: no-store"));
        const QByteArray expectedCsp = "default-src 'none'; script-src 'self'; style-src 'self'; "
            "img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; "
            "base-uri 'none'; form-action 'none'";
        QCOMPARE(headerOf(response, "Content-Security-Policy"), expectedCsp);
        QVERIFY(!response.contains("Access-Control-Allow-Origin"));
        QCOMPARE(bodyOf(response), QByteArray("{\"ok\":true}"));
        QCOMPARE(uploadCalls, 1);
        QCOMPARE(calls, 0);
        QCOMPARE(uploadPath, QString::fromLatin1(target));
        QCOMPARE(uploadBody, raw);
        QCOMPARE(uploadEncodedFileName, name);
        QCOMPARE(uploadRevision, rev);
    }

    void uploadLimitsAndContentTypes()
    {
        const QByteArray target = "/api/v1/tasks/11111111-2222-3333-4444-555555555555/attachments";
        const QByteArray one("x");
        QCOMPARE(statusOf(exchange(uploadFrame(target, one, QByteArray("Zg=="), QByteArray("1"),
                                                QByteArray("application/json")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame(target, one, QByteArray("Zg=="), QByteArray("1"),
                                                QByteArray("text/plain")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame(target, one, QByteArray("Zg=="), QByteArray("1"),
                                                QByteArray("application/octet-stream; charset=utf-8")))), 415);
        const QByteArray noType = head("POST", target) + origin + auth
            + "Content-Length: 1\r\nX-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-Revision: 1\r\n\r\nx";
        QCOMPARE(statusOf(exchange(noType)), 415);
        QCOMPARE(statusOf(exchange(uploadFrame(target, QByteArray(), QByteArray("Zg=="), QByteArray("1")))), 400);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(calls, 0);

        QCOMPARE(statusOf(exchange(uploadFrame(target, one, QByteArray("Zg=="), QByteArray("1")))), 201);
        QCOMPARE(uploadBody, one);
        QCOMPARE(uploadCalls, 1);

        QByteArray big(2 * 1024 * 1024, 'a');
        big[0] = '\0';
        big[big.size() - 1] = '\x7f';
        QCOMPARE(statusOf(exchange(uploadFrame(target, big, QByteArray("Zg=="), QByteArray("2")))), 201);
        QCOMPARE(uploadBody.size(), big.size());
        QCOMPARE(uploadBody, big);
        QCOMPARE(uploadCalls, 2);

        const QByteArray over = head("POST", target) + origin + auth
            + "Content-Type: application/octet-stream\r\nContent-Length: "
            + QByteArray::number(2 * 1024 * 1024 + 1)
            + "\r\nX-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-Revision: 3\r\n\r\n";
        QCOMPARE(statusOf(exchange(over)), 413);
        const QByteArray overflow = head("POST", target) + origin + auth
            + "Content-Type: application/octet-stream\r\nContent-Length: " + QByteArray(40, '9')
            + "\r\nX-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-Revision: 3\r\n\r\n";
        QCOMPARE(statusOf(exchange(overflow)), 413);
        QCOMPARE(uploadCalls, 2);

        const QByteArray api = "/api/v1/tasks";
        const QByteArray jsonOver = head("POST", api) + origin + auth
            + "Content-Type: application/json\r\nContent-Length: "
            + QByteArray::number(1024 * 1024 + 1) + "\r\n\r\n";
        QCOMPARE(statusOf(exchange(jsonOver)), 413);
        const QByteArray octet = head("POST", api) + origin + auth
            + "Content-Type: application/octet-stream\r\nContent-Length: 1\r\n\r\nx";
        QCOMPARE(statusOf(exchange(octet)), 415);
        QCOMPARE(uploadCalls, 2);
        QCOMPARE(calls, 0);

        const int jsonOverhead = QByteArray("{\"x\":\"\"}").size();
        const QByteArray payload(1024 * 1024 - jsonOverhead, 'b');
        const QByteArray jsonBody = "{\"x\":\"" + payload + "\"}";
        QCOMPARE(jsonBody.size(), 1024 * 1024);
        const QByteArray jsonBoundary = head("POST", api) + origin + auth
            + "Content-Type: application/json; charset=UTF-8\r\nContent-Length: "
            + QByteArray::number(jsonBody.size()) + "\r\n\r\n" + jsonBody;
        QCOMPARE(statusOf(exchange(jsonBoundary)), 200);
        QCOMPARE(calls, 1);
        QCOMPARE(body.value("x").toString().size(), payload.size());
    }

    void uploadHeaders()
    {
        const QByteArray target = "/api/v1/tasks/11111111-2222-3333-4444-555555555555/attachments";
        const QByteArray base = head("POST", target) + origin + auth
            + "Content-Type: application/octet-stream\r\nContent-Length: 1\r\n";
        QCOMPARE(statusOf(exchange(base + "\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-File-Name: Zg==\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-Revision: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-File-Name: \r\nX-KylinMemo-Revision: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-Revision: \r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-File-Name: Zg==\r\n"
                                         "X-KylinMemo-Revision: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(base + "X-KylinMemo-File-Name Zg==\r\nX-KylinMemo-Revision: 1\r\n\r\nx")), 400);
        const QByteArray nonAscii = base + "X-KylinMemo-File-Name: " + QByteArray("\xff", 1)
            + "\r\nX-KylinMemo-Revision: 1\r\n\r\nx";
        QCOMPARE(statusOf(exchange(nonAscii)), 400);
        QCOMPARE(statusOf(exchange(uploadFrame(target, QByteArray("x"), QByteArray(4097, 'A'),
                                                QByteArray("1")))), 400);
        QCOMPARE(statusOf(exchange(uploadFrame(target, QByteArray("x"), QByteArray("Zg=="),
                                                QByteArray(33, '1')))), 400);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(calls, 0);

        const QByteArray maxName(4096, 'B');
        const QByteArray maxRev(32, '9');
        QCOMPARE(statusOf(exchange(uploadFrame(target, QByteArray("x"), maxName, maxRev))), 201);
        QCOMPARE(uploadCalls, 1);
        QCOMPARE(uploadEncodedFileName, maxName);
        QCOMPARE(uploadRevision, maxRev);

        const QByteArray unicodeName = QString(512, QChar(0x65B0)).toUtf8().toBase64();
        QVERIFY(unicodeName.size() > 1024 && unicodeName.size() <= 4096);
        QCOMPARE(statusOf(exchange(uploadFrame(target, syntheticBytes(), unicodeName, QByteArray("7")))), 201);
        QCOMPARE(uploadCalls, 2);
        QCOMPARE(uploadEncodedFileName, unicodeName);
        QCOMPARE(uploadBody, syntheticBytes());
    }

    void uploadAccessAndSession()
    {
        const QByteArray target = "/api/v1/tasks/11111111-2222-3333-4444-555555555555/attachments";
        const QByteArray raw = syntheticBytes();
        const QByteArray bodyHeaders = "Content-Type: application/octet-stream\r\nContent-Length: "
            + QByteArray::number(raw.size())
            + "\r\nX-KylinMemo-File-Name: Zg==\r\nX-KylinMemo-Revision: 1\r\n\r\n";
        const QByteArray wrongOrigin = head("POST", target) + auth
            + "Origin: http://localhost\r\n" + bodyHeaders + raw;
        QCOMPARE(statusOf(exchange(wrongOrigin)), 403);
        const QByteArray noOrigin = head("POST", target) + auth + bodyHeaders + raw;
        QCOMPARE(statusOf(exchange(noOrigin)), 403);
        const QByteArray crossSite = head("POST", target) + origin + auth
            + "Sec-Fetch-Site: cross-site\r\n" + bodyHeaders + raw;
        QCOMPARE(statusOf(exchange(crossSite)), 403);
        const QByteArray wrongAuth = head("POST", target) + origin
            + "Authorization: Bearer " + QByteArray(64, '0') + "\r\n" + bodyHeaders + raw;
        QCOMPARE(statusOf(exchange(wrongAuth)), 401);
        const QByteArray noAuth = head("POST", target) + origin + bodyHeaders + raw;
        QCOMPARE(statusOf(exchange(noAuth)), 401);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(calls, 0);

        const QByteArray frame = uploadFrame(target, raw);
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
        socket.write(frame.left(frame.size() - 1));
        QTRY_COMPARE(socket.bytesToWrite(), qint64(0));
        QTest::qWait(30);
        server.rotateSession();
        socket.write(frame.right(1));
        QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(statusOf(socket.readAll()), 401);
        QCOMPARE(uploadCalls, 0);

        auth = "Authorization: Bearer "
            + QUrlQuery(server.launchUrl().fragment()).queryItemValue("token").toLatin1() + "\r\n";
        const QByteArray retried = exchange(uploadFrame(target, raw));
        QCOMPARE(statusOf(retried), 201);
        QCOMPARE(uploadCalls, 1);
        QCOMPARE(uploadBody, raw);
    }

    void uploadRouteAndHandler()
    {
        const QByteArray id = "11111111-2222-3333-4444-555555555555";
        const QByteArray exact = "/api/v1/tasks/" + id + "/attachments";
        const QByteArray raw = syntheticBytes();
        QCOMPARE(statusOf(exchange(uploadFrame(exact + "/extra", QByteArray("x")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame(exact + "/", QByteArray("x")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame("/api/v1/tasks/not-a-uuid/attachments", QByteArray("x")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame("/api/v1/tasks/AAAAAAAA-2222-3333-4444-555555555555/attachments",
                                                QByteArray("x")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame("/api/v1/tasks/11111111%2d2222-3333-4444-555555555555/attachments",
                                                QByteArray("x")))), 400);
        QCOMPARE(statusOf(exchange(uploadFrame("/api/v1/tasks/" + id + "/attachment", QByteArray("x")))), 415);
        QCOMPARE(statusOf(exchange(uploadFrame("/api/v1/tasks/" + id + "/attachments2", QByteArray("x")))), 415);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(calls, 0);

        const QByteArray good = uploadFrame(exact, raw);
        server.setUploadHandler({});
        QCOMPARE(statusOf(exchange(good)), 503);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(statusOf(get("/api/v1/tasks", auth)), 200);
        QCOMPARE(calls, 1);
        QCOMPARE(uploadCalls, 0);
    }

    void connectionLimitAndTimeout()
    {
        QTcpSocket idle[16];
        for (auto &socket : idle) {
            socket.setProxy(QNetworkProxy::NoProxy);
            socket.connectToHost(QHostAddress::LocalHost, port);
            QVERIFY(socket.waitForConnected(1000));
            socket.write("GET / HTTP/1.1\r\n");
            QCoreApplication::processEvents();
        }
        QVERIFY(get("/").isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(idle[0].state(), QAbstractSocket::UnconnectedState, 7000);
        QCOMPARE(statusOf(get("/")), 200);
    }

    void avatarCspOnlyAddsBlobToImgSrc()
    {
        const QByteArray csp = headerOf(get("/"), "Content-Security-Policy");
        QVERIFY(csp.contains("img-src 'self' blob:;"));
        QVERIFY(!csp.contains("data:"));
        QVERIFY(!csp.contains("unsafe-inline") && !csp.contains("unsafe-eval"));
        QCOMPARE(csp, QByteArray("default-src 'none'; script-src 'self'; style-src 'self'; "
            "img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; "
            "base-uri 'none'; form-action 'none'"));
    }

    void avatarBinaryRoundTripAndIsolation()
    {
        const QByteArray api = "/api/v1/profile/avatar";
        // 未挂接 binary handler 时返回 503，不回落到 JSON/upload handler。
        QCOMPARE(statusOf(get(api, auth)), 503);
        QCOMPARE(calls, 0);
        QCOMPARE(uploadCalls, 0);

        QByteArray pngBytes("\x89PNG\r\n\x1a\n", 8);
        const QByteArray trailer("png\0body\xff\r\n\r\nend", 15);
        pngBytes += trailer;
        int binaryCalls = 0;
        QByteArray lastMethod, lastType, lastBody;
        server.setBinaryHandler([&](const QByteArray &m, const QByteArray &ct, const QByteArray &b,
                                    QByteArray *mime, int *status) {
            ++binaryCalls;
            lastMethod = m;
            lastType = ct;
            lastBody = b;
            if (m == "GET") {
                if (b == "want-default") { *status = 204; return QByteArray(); }
                *status = 200;
                *mime = "image/png";
                return pngBytes;
            }
            *status = 200;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"ok\":true}");
        });

        const QByteArray read = get(api, auth);
        QCOMPARE(statusOf(read), 200);
        QCOMPARE(headerOf(read, "Content-Type"), QByteArray("image/png"));
        QCOMPARE(headerOf(read, "Content-Length"), QByteArray::number(pngBytes.size()));
        QCOMPARE(headerOf(read, "Cache-Control"), QByteArray("no-store"));
        QCOMPARE(headerOf(read, "X-Content-Type-Options"), QByteArray("nosniff"));
        QVERIFY(headerOf(read, "Content-Security-Policy").contains("img-src 'self' blob:;"));
        QCOMPARE(bodyOf(read), pngBytes);
        QCOMPARE(lastMethod, QByteArray("GET"));
        QCOMPARE(binaryCalls, 1);

        // 静态路径即使物理文件存在于 webRoot/profile 下也绝不提供头像。
        const QByteArray decoy = get("/profile/avatar.png", auth);
        QCOMPARE(statusOf(decoy), 404);
        QVERIFY(!decoy.contains("STATIC_DECOY_MUST_NEVER_BE_SERVED"));
        const QByteArray queryRead = get(api + "?v=2", auth + origin);
        QCOMPARE(statusOf(queryRead), 200);
        QCOMPARE(binaryCalls, 2);

        const QByteArray raw = syntheticBytes();
        const QByteArray put = avatarPutFrame(raw, "image/PNG");
        const int cut = put.size() - raw.size() + 3;
        const QByteArray putResponse = exchange(put.left(cut), put.mid(cut));
        QCOMPARE(statusOf(putResponse), 200);
        QCOMPARE(bodyOf(putResponse), QByteArray("{\"ok\":true}"));
        QCOMPARE(lastMethod, QByteArray("PUT"));
        QCOMPARE(lastType, QByteArray("image/png")); // 传输层规范化为小写
        QCOMPARE(lastBody, raw);

        QCOMPARE(statusOf(exchange(avatarPutFrame(raw, "image/jpeg"))), 200);
        QCOMPARE(lastType, QByteArray("image/jpeg"));
        QCOMPARE(statusOf(exchange(avatarPutFrame(raw, "image/webp"))), 200);
        QCOMPARE(lastType, QByteArray("image/webp"));

        const QByteArray del = exchange(head("DELETE", api) + auth + origin + "Content-Length: 0\r\n\r\n");
        QCOMPARE(statusOf(del), 200);
        QCOMPARE(lastMethod, QByteArray("DELETE"));
        QVERIFY(lastBody.isEmpty());

        // 全程零 JSON / 上传 handler 调用，外层 flush 钩子不会被触发。
        QCOMPARE(calls, 0);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(binaryCalls, 6);

        // 204 默认响应无 Content-Length、无 body，保留 no-store 与安全头。
        server.setBinaryHandler([](const QByteArray &, const QByteArray &, const QByteArray &,
                                   QByteArray *mime, int *status) {
            *status = 204;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"mustNotBeSent\":1}");
        });
        const QByteArray none = get(api, auth);
        QCOMPARE(statusOf(none), 204);
        QVERIFY(none.startsWith("HTTP/1.1 204 No Content\r\n"));
        QVERIFY(headerOf(none, "Content-Length").isEmpty());
        QVERIFY(!none.left(none.indexOf("\r\n\r\n")).contains("Content-Length"));
        QCOMPARE(headerOf(none, "Cache-Control"), QByteArray("no-store"));
        QVERIFY(headerOf(none, "X-Content-Type-Options").contains("nosniff"));
        QVERIFY(headerOf(none, "Content-Security-Policy").contains("img-src 'self' blob:;"));
        QVERIFY(bodyOf(none).isEmpty());
        QCOMPARE(calls, 0);
    }

    void avatarAuthOriginHostAndMethods()
    {
        const QByteArray api = "/api/v1/profile/avatar";
        int binaryCalls = 0;
        server.setBinaryHandler([&](const QByteArray &, const QByteArray &, const QByteArray &,
                                    QByteArray *mime, int *status) {
            ++binaryCalls;
            *status = 200;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"ok\":true}");
        });
        const auto token = QUrlQuery(server.launchUrl().fragment()).queryItemValue("token").toLatin1();
        QCOMPARE(statusOf(get(api)), 401);
        QCOMPARE(statusOf(get(api + "?token=" + token, "Cookie: token=" + token + "\r\n")), 401);
        QCOMPARE(statusOf(get(api, "Authorization: Bearer " + QByteArray(64, '0') + "\r\n")), 401);
        QCOMPARE(statusOf(get(api, auth + "Origin: http://localhost\r\n")), 403);
        QCOMPARE(statusOf(get(api, auth + "Origin: null\r\n")), 403);
        QCOMPARE(statusOf(get(api, auth + "Sec-Fetch-Site: cross-site\r\n")), 403);
        QCOMPARE(statusOf(exchange("GET " + api + " HTTP/1.1\r\nHost: localhost\r\n" + auth + "\r\n")), 403);

        const QByteArray putBase = head("PUT", api) + auth + "Content-Type: image/png\r\nContent-Length: 1\r\n";
        QCOMPARE(statusOf(exchange(putBase + "\r\nx")), 403); // 写请求缺 Origin
        QCOMPARE(statusOf(exchange(putBase + "Origin: null\r\n\r\nx")), 403);
        QCOMPARE(statusOf(exchange(putBase + "Origin: http://localhost\r\n\r\nx")), 403);
        const QByteArray delBase = head("DELETE", api) + auth + "\r\n";
        QCOMPARE(statusOf(exchange(delBase)), 403);

        for (const QByteArray &verb : {QByteArray("POST"), QByteArray("PATCH"), QByteArray("OPTIONS")}) {
            const QByteArray bad = head(verb, api) + auth + origin + json("{}");
            QCOMPARE(statusOf(exchange(bad)), 405);
        }

        // 非精确路径绝不进入头像二进制路由，也不回落 JSON 处理 image/png。
        for (const QByteArray &other : {QByteArray("/api/v1/profile/avatar/"),
                                        QByteArray("/api/v1/profile/avatar2"),
                                        QByteArray("/api/v1/profile/Avatar")}) {
            const QByteArray frame = head("PUT", other) + auth + origin
                + "Content-Type: image/png\r\nContent-Length: 1\r\n\r\nx";
            QCOMPARE(statusOf(exchange(frame)), 415);
        }
        for (const QByteArray &badPath : {QByteArray("/api/v1/profile/%61vatar"),
                                          QByteArray("/api/v1/profile/../avatar"),
                                          QByteArray("/api/v1//profile/avatar"),
                                          QByteArray("/profile/avatar.png")}) {
            const QByteArray r = badPath.startsWith("/profile/")
                ? get(badPath, auth) : exchange(head("PUT", badPath) + auth + origin
                    + "Content-Type: image/png\r\nContent-Length: 1\r\n\r\nx");
            QVERIFY(statusOf(r) >= 400);
            QVERIFY(!r.contains("STATIC_DECOY_MUST_NEVER_BE_SERVED"));
        }
        QCOMPARE(binaryCalls, 0);
        QCOMPARE(calls, 0);
        QCOMPARE(uploadCalls, 0);
    }

    void avatarContentTypeAndByteLimits()
    {
        const QByteArray api = "/api/v1/profile/avatar";
        int binaryCalls = 0;
        QByteArray received;
        server.setBinaryHandler([&](const QByteArray &, const QByteArray &, const QByteArray &b,
                                    QByteArray *mime, int *status) {
            ++binaryCalls;
            received = b;
            *status = 200;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"ok\":true}");
        });

        for (const QByteArray &type : {QByteArray("application/json"), QByteArray("application/octet-stream"),
                                       QByteArray("image/gif"), QByteArray("image/svg+xml"),
                                       QByteArray("image/bmp"), QByteArray("image/png; charset=utf-8"),
                                       QByteArray("image/webp;quality=1")}) {
            QCOMPARE(statusOf(exchange(avatarPutFrame("x", type))), 415);
        }
        const QByteArray noType = head("PUT", api) + auth + origin + "Content-Length: 1\r\n\r\nx";
        QCOMPARE(statusOf(exchange(noType)), 415);

        QCOMPARE(statusOf(exchange(head("PUT", api) + origin + auth
            + "Content-Type: image/png\r\nContent-Length: 0\r\n\r\n")), 400);
        QCOMPARE(statusOf(exchange(head("DELETE", api) + origin + auth
            + "Content-Length: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(head("GET", api) + auth
            + "Content-Length: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(head("PUT", api) + origin + auth
            + "Content-Type: image/png\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx")), 400);
        QCOMPARE(statusOf(exchange(head("PUT", api) + origin + auth
            + "Content-Type: image/png\r\nTransfer-Encoding: chunked\r\n\r\nx")), 400);
        QCOMPARE(binaryCalls, 0);
        QCOMPARE(calls, 0);

        // 头像上限 4 MiB：超过 4 MiB 的 Content-Length 在头部阶段即 413（不读 body）。
        const QByteArray overHead = head("PUT", api) + origin + auth + "Content-Type: image/png\r\nContent-Length: ";
        QCOMPARE(statusOf(exchange(overHead + QByteArray::number(4 * 1024 * 1024 + 1) + "\r\n\r\n")), 413);
        QCOMPARE(statusOf(exchange(overHead + QByteArray(40, '9') + "\r\n\r\n")), 413);
        // JSON 的 1 MiB 上限不受头像放宽影响。
        const QByteArray jsonOver = head("POST", "/api/v1/tasks") + origin + auth
            + "Content-Type: application/json\r\nContent-Length: "
            + QByteArray::number(1024 * 1024 + 1) + "\r\n\r\n";
        QCOMPARE(statusOf(exchange(jsonOver)), 413);
        QCOMPARE(binaryCalls, 0);

        // 超过附件 2 MiB 上限但在头像 4 MiB 上限内的真实二进制负载可完整分片送达。
        QByteArray big(2 * 1024 * 1024 + 64 * 1024, '\0');
        for (int i = 0; i < big.size(); i += 4096) big[i] = char((i / 4096) % 251);
        const QByteArray ok = exchange(avatarPutFrame(big, "image/jpeg"), {}, 15000);
        QCOMPARE(statusOf(ok), 200);
        QCOMPARE(received.size(), big.size());
        QVERIFY(received == big);
        QCOMPARE(binaryCalls, 1);
        QCOMPARE(calls, 0);
    }

    void avatarBinaryErrorsAndSessionRotation()
    {
        const QByteArray api = "/api/v1/profile/avatar";
        const QByteArray fakePng = QByteArray("\x89PNG\r\n\x1a\n", 8) + "SECRET_PNG_BYTES";
        server.setBinaryHandler([&fakePng](const QByteArray &, const QByteArray &, const QByteArray &,
                                           QByteArray *mime, int *status) {
            *status = 500;
            *mime = "image/png"; // 非 200 绝不按 image/png 原样发送
            return fakePng;
        });
        const QByteArray err500 = get(api, auth);
        QCOMPARE(statusOf(err500), 500);
        QCOMPARE(headerOf(err500, "Content-Type"), QByteArray("application/json; charset=utf-8"));
        QVERIFY(!err500.contains(fakePng));
        QVERIFY(!err500.contains("SECRET_PNG_BYTES"));
        QCOMPARE(bodyOf(err500), QByteArray("{\"error\":\"Internal Server Error\"}"));

        server.setBinaryHandler([](const QByteArray &, const QByteArray &, const QByteArray &,
                                   QByteArray *mime, int *status) {
            *status = 500;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"error\":\"private /home/user/.local/share/kylinmemo\"}");
        });
        const QByteArray privateErr = get(api, auth);
        QCOMPARE(statusOf(privateErr), 500);
        QVERIFY(!privateErr.contains("private /home"));
        QVERIFY(QJsonDocument::fromJson(bodyOf(privateErr)).object().contains("error"));

        server.setBinaryHandler([](const QByteArray &, const QByteArray &, const QByteArray &,
                                   QByteArray *mime, int *status) {
            *status = 422;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"error\":\"pixels too large\"}");
        });
        const QByteArray err422 = get(api, auth);
        QCOMPARE(statusOf(err422), 422);
        QCOMPARE(bodyOf(err422), QByteArray("{\"error\":\"pixels too large\"}"));

        // 空 200 PNG 属内部错误，不应作为 image/png 下发。
        server.setBinaryHandler([](const QByteArray &, const QByteArray &, const QByteArray &,
                                   QByteArray *mime, int *status) {
            *status = 200;
            *mime = "image/png";
            return QByteArray();
        });
        QCOMPARE(statusOf(get(api, auth)), 500);

        // 请求体接收中轮换会话 -> 401 且 handler 不被调用。
        int callsAfterRotation = 0;
        server.setBinaryHandler([&](const QByteArray &, const QByteArray &, const QByteArray &,
                                    QByteArray *mime, int *status) {
            ++callsAfterRotation;
            *status = 200;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"ok\":true}");
        });
        const QByteArray frame = avatarPutFrame("abc", "image/png");
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
        socket.write(frame.left(frame.size() - 1));
        QTRY_COMPARE(socket.bytesToWrite(), qint64(0));
        QTest::qWait(30);
        server.rotateSession();
        socket.write(frame.right(1));
        QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(statusOf(socket.readAll()), 401);
        QCOMPARE(statusOf(exchange(frame)), 401);
        QCOMPARE(callsAfterRotation, 0);
        QCOMPARE(calls, 0);

        auth = "Authorization: Bearer "
            + QUrlQuery(server.launchUrl().fragment()).queryItemValue("token").toLatin1() + "\r\n";
        const QByteArray retriedFrame = avatarPutFrame("abc", "image/png");
        QCOMPARE(statusOf(exchange(retriedFrame)), 200);
        QCOMPARE(callsAfterRotation, 1);
    }

    void writeGateFreezeKeepsReadsAndHandshake()
    {
        const QByteArray api = "/api/v1/profile/avatar";
        const QByteArray handshakePath = "/api/v1/update/handshake/ack";
        int binaryCalls = 0, gateCalls = 0;
        bool frozen = false;
        server.setBinaryHandler([&](const QByteArray &, const QByteArray &, const QByteArray &,
                                    QByteArray *mime, int *status) {
            ++binaryCalls;
            *status = 200;
            *mime = "application/json; charset=utf-8";
            return QByteArray("{\"ok\":true}");
        });
        server.setWriteGate([&](const QByteArray &m, const QString &p) {
            ++gateCalls;
            if (!frozen) return true;
            if (m == "GET") return true; // 只读 GET 保持可用
            if (p == QString::fromLatin1(handshakePath)) return true; // 保存握手本身不被拒
            return false;
        });

        const QByteArray taskPost = head("POST", "/api/v1/tasks") + auth + origin + json("{}");
        QCOMPARE(statusOf(exchange(taskPost)), 200);
        QCOMPARE(calls, 1);
        QCOMPARE(statusOf(exchange(avatarPutFrame("x", "image/png"))), 200);
        QCOMPARE(binaryCalls, 1);

        frozen = true;
        // 冻结期：只读 GET、保存握手全部 200；普通写入、头像 PUT/DELETE、附件上传全部 409 且不进入 handler。
        QCOMPARE(statusOf(get("/api/v1/tasks", auth)), 200);
        QCOMPARE(calls, 2);
        QCOMPARE(statusOf(get(api, auth)), 200);
        QCOMPARE(binaryCalls, 2);
        const QByteArray handshake = head("POST", handshakePath) + auth + origin + json("{}");
        QCOMPARE(statusOf(exchange(handshake)), 200);
        QCOMPARE(calls, 3);

        QCOMPARE(statusOf(exchange(taskPost)), 409);
        QCOMPARE(statusOf(exchange(avatarPutFrame("x", "image/png"))), 409);
        QCOMPARE(statusOf(exchange(head("DELETE", api) + auth + origin + "\r\n")), 409);
        QCOMPARE(statusOf(exchange(uploadFrame(
            "/api/v1/tasks/11111111-2222-3333-4444-555555555555/attachments", "abc"))), 409);
        const QByteArray frozenBody = bodyOf(exchange(taskPost));
        QVERIFY(QJsonDocument::fromJson(frozenBody).object().contains("error"));
        QCOMPARE(calls, 3);
        QCOMPARE(binaryCalls, 2);
        QCOMPARE(uploadCalls, 0);
        QCOMPARE(statusOf(get("/", {})), 200); // 静态资源不受影响

        // 会话/Host 校验先于 gate：未认证或错误 Host 请求返回 401/403 且绝不触发 gate。
        const int gateBeforeBadAuth = gateCalls;
        QCOMPARE(statusOf(exchange(head("POST", "/api/v1/tasks") + origin + json("{}"))), 401);
        QCOMPARE(statusOf(exchange(head("PUT", api) + origin + "Content-Type: image/png\r\n"
                                       "Content-Length: 1\r\n\r\nx")), 401);
        QCOMPARE(statusOf(exchange("POST /api/v1/tasks HTTP/1.1\r\nHost: localhost\r\n" + auth
                                   + origin + json("{}"))), 403);
        QCOMPARE(gateCalls, gateBeforeBadAuth);
        QCOMPARE(calls, 3);

        // 解冻与摘除 gate 均恢复放行。
        frozen = false;
        QCOMPARE(statusOf(exchange(taskPost)), 200);
        QCOMPARE(statusOf(exchange(avatarPutFrame("x", "image/png"))), 200);
        frozen = true;
        server.setWriteGate({});
        QCOMPARE(statusOf(exchange(taskPost)), 200);
        QCOMPARE(calls, 5);
        QCOMPARE(binaryCalls, 3);
    }
};

QTEST_GUILESS_MAIN(LocalWebTest)
#include "tst_localweb.moc"
