#ifndef KYLINMEMO_LOCALWEBSERVER_H
#define KYLINMEMO_LOCALWEBSERVER_H

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QUrl>
#include <functional>

class QTcpServer;
class QTcpSocket;

namespace kl {

// One loopback listener and one session per application run. The handler runs
// synchronously on this object's thread, after transport and session checks.
class LocalWebServer : public QObject
{
    Q_OBJECT
public:
    using Handler = std::function<QJsonObject(const QByteArray &method, const QString &path,
                                              const QJsonObject &body, int *status)>;
    // Exact task attachment upload route: raw bytes plus still-encoded metadata.
    using UploadHandler = std::function<QJsonObject(const QString &path, const QByteArray &body,
                                                    const QByteArray &encodedFileName,
                                                    const QByteArray &revision, int *status)>;
    // Dedicated raw/binary endpoints (exact /api/v1/profile/avatar only). Never routed
    // through Handler/UploadHandler so they do not trigger JSON/upload note flush hooks.
    // Returns payload bytes. Only status == 200 with *mime == "image/png" is sent raw as
    // image/png; every other reply is sent as JSON (and passed through replyJson safety).
    using BinaryHandler = std::function<QByteArray(const QByteArray &method,
                                                   const QByteArray &contentType,
                                                   const QByteArray &body,
                                                   QByteArray *mime, int *status)>;
    // Runs on the server thread after host/origin/session checks, immediately before
    // /api/v1/ dispatch. Return true to allow, false to reject with 409. Unset = allow all.
    // Freeze owners can return true for read-only GET and their save-handshake paths.
    using WriteGate = std::function<bool(const QByteArray &method, const QString &path)>;

    explicit LocalWebServer(QObject *parent = nullptr);
    bool start(const QString &webRoot, QString *error = nullptr);
    static bool isBrowserPortAllowed(quint16 port);
    // Invalidate open tabs and in-flight writes when replacing the database.
    void rotateSession();
    // Contains a session secret in the fragment. Never log this URL.
    QUrl launchUrl(const QString &taskId = QString()) const;
    void setHandler(Handler handler);
    void setUploadHandler(UploadHandler handler);
    void setBinaryHandler(BinaryHandler handler);
    void setWriteGate(WriteGate gate);

private:
    struct Request;
    void acceptConnections();
    void dispatch(QTcpSocket *socket, const Request &request);

    QTcpServer *const m_listener;
    int m_connections = 0;
    QString m_webRoot;
    QByteArray m_host;
    QByteArray m_token;
    Handler m_handler;
    UploadHandler m_uploadHandler;
    BinaryHandler m_binaryHandler;
    WriteGate m_writeGate;
};

} // namespace kl

#endif // KYLINMEMO_LOCALWEBSERVER_H
