#ifndef KYLINLIST_WEBTASKAPI_H
#define KYLINLIST_WEBTASKAPI_H

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <functional>

namespace kl {

class TaskStore;

// 传输层完成会话校验后，在 TaskStore 所在线程同步分派。这里不持有第二份任务快照。
class WebTaskApi : public QObject
{
    Q_OBJECT
public:
    explicit WebTaskApi(TaskStore *store, QObject *parent = nullptr);
    void setDesktopHandler(std::function<bool(const QString &, bool)> handler);
    QJsonObject handle(const QByteArray &method, const QString &path, const QJsonObject &body, int *status);

signals:
    // 原生便签、提醒等经同一 store 写入时也通知页面刷新。
    void snapshotChanged();

private:
    QPointer<TaskStore> m_store;
    std::function<bool(const QString &, bool)> m_desktopHandler;
};

} // namespace kl

#endif // KYLINLIST_WEBTASKAPI_H
