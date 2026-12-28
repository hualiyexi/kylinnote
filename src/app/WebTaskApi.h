#ifndef KYLINMEMO_WEBTASKAPI_H
#define KYLINMEMO_WEBTASKAPI_H

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <functional>

#include "ProfileAvatarStore.h"

namespace kl {

class LocalWebServer;
class TaskStore;

// 传输层完成会话校验后，在 TaskStore 所在线程同步分派。这里不持有第二份任务快照。
class WebTaskApi : public QObject
{
    Q_OBJECT
public:
    explicit WebTaskApi(TaskStore *store, QObject *parent = nullptr);
    ~WebTaskApi() override;
    void setDesktopHandler(std::function<bool(const QString &, bool)> handler);
    void setSettingsHandler(std::function<QJsonObject(const QByteArray &, const QJsonObject &, int *)> handler);
    // 上传或删除自定义头像成功后，把本机头像偏好同步回 custom；由应用层写入设置。
    void setAvatarChoiceResetHandler(std::function<void()> handler);
    QJsonObject handle(const QByteArray &method, const QString &path, const QJsonObject &body, int *status);
    QJsonObject handleUpload(const QString &path, const QByteArray &body,
                             const QByteArray &encodedFileName, const QByteArray &revision, int *status);
    // 头像二进制接口：GET 200 返回 image/png 原始字节，其余为 JSON。不访问 TaskStore 或便签 flush。
    QByteArray handleAvatar(const QByteArray &method, const QByteArray &contentType,
                            const QByteArray &body, QByteArray *mime, int *status);

signals:
    // 原生便签、提醒等经同一 store 写入时也通知页面刷新。
    void snapshotChanged();

private:
    void attachAvatarHandler(LocalWebServer *server);

    QPointer<TaskStore> m_store;
    QPointer<LocalWebServer> m_avatarServer;
    ProfileAvatarStore m_avatars;
    std::function<void()> m_avatarChoiceResetHandler;
    std::function<bool(const QString &, bool)> m_desktopHandler;
    std::function<QJsonObject(const QByteArray &, const QJsonObject &, int *)> m_settingsHandler;
};

} // namespace kl

#endif // KYLINMEMO_WEBTASKAPI_H
