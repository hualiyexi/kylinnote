#ifndef KYLINLIST_INSTALL_COORDINATOR_H
#define KYLINLIST_INSTALL_COORDINATOR_H

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <functional>

#include "../../platform/UpdateJob.h"
#include "UpdateManifest.h"

namespace kl {
namespace updates {

// 更新安装协调器（纯 QtCore，不依赖 Qt Widgets，便于 CTest 完整覆盖）：
// 负责“确认后浏览器保存握手 -> 超时/leave/观察窗 -> 冻结 -> 本地落盘 -> 备份 ->
// 严格验包 -> 写 pending/job -> 独立助手或系统安装器交接 -> 退出”的顺序与状态机。
// 交接成功前绝不调用 requestQuit；任何失败都解冻并恢复运行。
class InstallCoordinator : public QObject {
    Q_OBJECT
public:
    enum class Phase { Idle, Saving, Committing, Failed };
    enum class HandoffMode {
        StandaloneHelper,  // user-bundle tar / Windows Setup：独立助手安装
        ExternalDeb,       // .deb：系统图形 deb 安装器授权安装，交接后退出
        ManualReveal       // zip（或非标准目录 user-bundle 回退）：只展示文件手动安装，不退出
    };

    struct Hooks {
        std::function<bool(QString *error)> localSave;
        std::function<void()> freezeUi;
        std::function<void()> unfreezeUi;
        std::function<bool(const QString &packagePath, QString *backupPath, QString *error)> exportBackup;
        // 为空时使用内置默认严格校验（verifyPackageFile + Linux user-bundle tar 预检）。
        std::function<bool(const QString &packagePath, const UpdateArtifact &artifact,
                          PackageKind kind, QString *error)> verifyPackage;
        // 填充 UpdateJob 的 dataDir / lockFilePath / installDir（relaunch 默认 true）。
        std::function<bool(UpdateJob *job, QString *error)> prepareJobPaths;
        // 写 Settings PendingInstall（以及 sync）；job 已含 targetVersion/sha/variant 等字段。
        std::function<bool(const UpdateJob &job, QString *error)> savePendingSettings;
        std::function<void()> clearPendingSettings;
        std::function<bool(const UpdateJob &job, const QString &jobFilePath, QString *error)> launchHelper;
        std::function<bool(const QString &packagePath, HandoffMode mode, QString *error)> launchExternal;
        std::function<void()> requestQuit;
        std::function<void()> openBrowser;
    };

    explicit InstallCoordinator(QObject *parent = nullptr);
    ~InstallCoordinator() override;

    void setHooks(const Hooks &hooks);
    void setTimeoutMs(int ms);
    void setPresenceWindowMs(int ms);
    void setQuietWindowMs(int ms);
    void setCommitDelayMs(int ms);
    void setBrowserFallbackDelayMs(int ms);

    Phase phase() const { return m_phase; }
    bool isFrozen() const { return m_frozen; }
    bool isActive() const { return m_phase == Phase::Saving || m_phase == Phase::Committing; }
    HandoffMode effectiveMode() const { return m_mode; }
    QString handshakeId() const { return m_handshakeId; }
    QString lastMessage() const { return m_message; }
    QJsonObject stateJson(const QString &clientId = QString()) const;

    // 用户已在原生确认框（或 Web 自己的确认框）确认后才调用；本函数不会退出进程。
    // sourceUrl 为本次已下载安装包的完整 URL（UpdateService::downloadUrl()）。
    bool beginInstall(const QString &packagePath, const UpdateArtifact &artifact,
                      const QString &targetVersion, PackageKind kind, HandoffMode requestedMode,
                      const QUrl &sourceUrl, bool focusBrowserIfNone, QString *error = nullptr);

    QJsonObject poll(const QJsonObject &body, int *httpStatus);
    QJsonObject ack(const QJsonObject &body, int *httpStatus);
    QJsonObject leave(const QJsonObject &body, int *httpStatus);
    QJsonObject cancel(const QJsonObject &body, int *httpStatus);

    // 应用正常退出/销毁前调用：停止所有定时器并切断 hooks，不再触碰业务对象。
    void abortForShutdown();

signals:
    void stateChanged();
    void failed(const QString &message);
    void manualInstallReady(const QString &message);

private:
    struct RegisteredClient {
        qint64 lastSeenMs = 0;
        bool dirty = false;
    };

    void expireIfNeeded();
    void maybeAdvanceSettle(bool restartTimer = false);
    void handleTimeout();
    void handleSettleTimeout();
    void handleBrowserFallback();
    void runCommit();
    void completeHandoffAndQuit(const QString &message);
    void abortToFailed(const QString &message);
    void cleanupJobArtifacts();
    void resetRunBookkeeping();
    static bool validClientId(const QString &clientId);
    static QString defaultError(const QString &error, const QString &fallback);

    Hooks m_hooks;
    Phase m_phase = Phase::Idle;
    HandoffMode m_mode = HandoffMode::StandaloneHelper;
    PackageKind m_kind = PackageKind::Deb;
    QString m_packageKind;
    QString m_variant;
    QString m_targetVersion;
    QString m_packagePath;
    QUrl m_sourceUrl;
    UpdateArtifact m_artifact;
    UpdateJob m_job;
    QString m_jobFilePath;
    QString m_handshakeId;
    QString m_message;

    QHash<QString, RegisteredClient> m_registered;
    QSet<QString> m_participants;
    QSet<QString> m_acked;

    bool m_frozen = false;
    bool m_uiFrozen = false;
    bool m_pendingSaved = false;
    bool m_jobFilesWritten = false;
    bool m_settling = false;
    bool m_focusBrowserIfNone = false;
    bool m_browserOpened = false;

    qint64 m_deadlineMs = 0;
    int m_timeoutMs = 30000;
    int m_presenceWindowMs = 30000;
    int m_quietWindowMs = 1500;
    int m_commitDelayMs = 150;
    int m_browserFallbackDelayMs = 2500;

    QTimer m_timeoutTimer;
    QTimer m_settleTimer;
    QTimer m_commitTimer;
    QTimer m_browserTimer;
};

} // namespace updates
} // namespace kl

#endif // KYLINLIST_INSTALL_COORDINATOR_H
