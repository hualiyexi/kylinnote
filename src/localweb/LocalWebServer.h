#ifndef KYLINLIST_LOCALWEBSERVER_H
#define KYLINLIST_LOCALWEBSERVER_H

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

    explicit LocalWebServer(QObject *parent = nullptr);
    bool start(const QString &webRoot, QString *error = nullptr);
    static bool isBrowserPortAllowed(quint16 port);
    // Invalidate open tabs and in-flight writes when replacing the database.
    void rotateSession();
    // Contains a session secret in the fragment. Never log this URL.
    QUrl launchUrl(const QString &taskId = QString()) const;
    void setHandler(Handler handler);
    void setUploadHandler(UploadHandler handler);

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
};

} // namespace kl

#endif // KYLINLIST_LOCALWEBSERVER_H
