#pragma once
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
class QTimer;
namespace kl {
class TaskStore;
class ReminderScheduler;
class NoteManager;
class LocalWebServer;
class TodayWidget;
class TrayController;
class InstanceChannel;
class ReminderPopup;
class DbusAdapter;
class UpdateDialog;
class StatsDialog;
class StatsService;
namespace updates {
class UpdateService;
class InstallCoordinator;
}
// 装配业务服务与各类展示窗口；平台能力通过独立适配器接入。
class KylinMemoApp : public QObject {
    Q_OBJECT
public:
    explicit KylinMemoApp(QObject* parent = nullptr);
    ~KylinMemoApp() override;
    // isolatedRun：--smoke-test / 独立数据目录的隔离运行，禁止写真实自启与用户配置。
    bool init(QString* error = nullptr, bool startHidden = false, bool isolatedRun = false);
    bool importBackup(const QString& path);
    // 检查全部界面内容已保存、编辑会话已结束；不退出应用。
    // 普通退出与更新安装共用此准入条件。
    bool prepareForExit();
public slots:
    void shutdown();

private slots:
    // UpdateDialog::postponeRequested()：暂缓自动提醒 7 天并关闭对话框。
    void handleUpdatePostpone();

private:
    bool startWeb(QString* error);
    void openTask(const QString& id = QString(), bool quickAdd = false);
    void showToday();
    TodayWidget* ensureTodayWidget();
    void restoreTodayWidgetOnStartup();
    void scheduleTodayPersist();
    void persistTodayPresentation(bool writeOpen, bool open, bool syncNow = false);
    void requestQuit();
    void showReminder(QString entityId, QString reminderId);
    void setupUpdates();
    void setupStats();
    void configureInstallCoordinator();
    void restartAutomaticUpdateChecksIfAllowed();
    bool verifyManagedUserBundleRoot(QString *error) const;
    void cleanupUpdateJobDirectory(const QString &jobId);
    QJsonObject handleWorkspaceWidths(const QByteArray &method, const QJsonObject &body, int *status);
    QJsonObject handleUpdateRoute(const QByteArray &method, const QString &path,
                                 const QJsonObject &body, int *status);
    UpdateDialog* ensureUpdateDialog();
    void openStats();
    void openUpdateCheck();
    void openUpdateSettings();
    void handleCheckFinished(bool updateAvailable, const QString& message, bool automatic);
    void requestUpdateInstall(const QString& filePath);
    void evaluatePendingInstall();
    void pruneUpdateBackups();
    void initializeDefaultAutostart();
    TaskStore* m_store = nullptr;
    ReminderScheduler* m_reminders = nullptr;
    NoteManager* m_notes = nullptr;
    LocalWebServer* m_web = nullptr;
    QPointer<TodayWidget> m_today;
    QTimer* m_todaySaveTimer = nullptr;
    TrayController* m_tray = nullptr;
    InstanceChannel* m_channel = nullptr;
    DbusAdapter* m_dbus = nullptr;
    updates::UpdateService* m_updateService = nullptr;
    updates::InstallCoordinator* m_installCoordinator = nullptr;
    StatsService* m_statsService = nullptr;
    QPointer<UpdateDialog> m_updateDialog;
    QPointer<StatsDialog> m_statsDialog;
    QMap<QString, QPointer<ReminderPopup>> m_popups;
    bool m_shutdown = false;
    bool m_restoring = false;
    bool m_updateBusy = false;
    bool m_isolatedRun = false;
    bool m_todayRestoring = false;
    bool m_todayGeometryRestoreSuppressed = false;
    QRect m_todayRestoredGeometry;
};
}  // namespace kl
