#include "KylinListApp.h"
#include "../db/Database.h"
#include "../platform/Autostart.h"
#include "../platform/InstanceChannel.h"
#include "../ui/ReminderPopup.h"
#include "../ui/StatsDialog.h"
#include "../ui/TodayWidget.h"
#include "../localweb/LocalWebServer.h"
#include "../platform/ScreenFit.h"
#include "WebTaskApi.h"
#include <QDesktopServices>
#include <QFileDialog>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include "../ui/UpdateDialog.h"
#include "NoteManager.h"
#include "ReminderScheduler.h"
#include "Settings.h"
#include "StatsService.h"
#include "TaskStore.h"
#include "TrayController.h"
#include "updates/InstallIdentity.h"
#include "updates/UpdateService.h"
#include "../platform/UpdateInstaller.h"
#ifdef KYLINLIST_HAVE_DBUS
#include "DbusAdapter.h"
#endif
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
namespace kl {
namespace {
QString reminderPopupKey(const QString &entityId, const QString &reminderId)
{
    return entityId + QLatin1Char('/') + reminderId;
}
// 弹窗存活的完整条件：任务仍存在、active、未删除、清单未归档，且提醒仍指向已到期的当前计划。
bool reminderPopupValid(TaskStore *store, class ReminderPopup *popup)
{
    const Entity task = store->entity(popup->entityId());
    if (task.id.isEmpty() || task.kind != EntityKind::Task || task.deleted || task.status != TaskStatus::Active
        || store->isListArchived(task.listId))
        return false;
    for (const TaskReminder &reminder : task.reminders) {
        if (reminder.id != popup->reminderId())
            continue;
        return reminder.triggerAt.isValid() && reminder.triggerAt <= appNow();
    }
    return false;
}
}
KylinListApp::KylinListApp(QObject* parent) : QObject(parent) {
}
KylinListApp::~KylinListApp() {
    shutdown();
}
bool KylinListApp::init(QString* error, bool startHidden, bool isolatedRun) {
    m_isolatedRun = isolatedRun || !qEnvironmentVariable("KYLINLIST_DATA_DIR").isEmpty();
    if (!Database::instance().open(error))
        return false;
    m_store = new TaskStore(Database::instance().connection(), this);
    if (!m_store->load(error))
        return false;
    m_notes = new NoteManager(m_store, this);
    if (!startWeb(error)) return false;
    m_tray = new TrayController(m_notes, this);
    const auto locate = [this](const QString& id) { openTask(id); };
    connect(m_tray, &TrayController::panelRequested, this, [this]() { openTask(); });
    connect(m_tray, &TrayController::newTaskRequested, this, [this]() { openTask({}, true); });
    connect(m_tray, &TrayController::taskRequested, this, locate);
    connect(m_tray, &TrayController::quitRequested, this, &KylinListApp::requestQuit);
    connect(m_tray, &TrayController::todayRequested, this, &KylinListApp::showToday);
    connect(m_tray, &TrayController::statsRequested, this, &KylinListApp::openStats);
    connect(m_tray, &TrayController::updateRequested, this, &KylinListApp::openUpdateCheck);
    connect(m_tray, &TrayController::backupRequested, this, [this]() {
        const QString path = QFileDialog::getSaveFileName(nullptr, QStringLiteral("导出备份"),
            QStringLiteral("kylinlist.klb"), QStringLiteral("麒麟清单备份 (*.klb)"));
        if (path.isEmpty()) return;
        if (!m_notes->flushAll() || !m_store->exportBackup(path))
            QMessageBox::warning(nullptr, QStringLiteral("备份失败"), m_store->lastError());
        else m_tray->notifyInfo(QStringLiteral("备份已导出"));
    });
    connect(m_tray, &TrayController::restoreRequested, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(nullptr, QStringLiteral("覆盖恢复"),
            QString(), QStringLiteral("麒麟清单备份 (*.klb)"));
        if (path.isEmpty()) return;
        if (QMessageBox::warning(nullptr, QStringLiteral("确认覆盖恢复"),
                QStringLiteral("将用备份替换所有本地数据。请先保存并关闭网页中的草稿。此操作无法撤销，是否继续？"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
            importBackup(path);
    });
    connect(m_notes, &NoteManager::taskOpenRequested, this, locate);
    connect(m_store, &TaskStore::errorOccurred, m_tray, &TrayController::notify);
    m_tray->show();
    m_notes->restoreAll();
    m_channel = new InstanceChannel(this);
    QString ipcError;
    if (!m_channel->listen(&ipcError))
        qWarning() << "Instance channel:" << ipcError;
    connect(m_channel, &InstanceChannel::showAllRequested, this, [this]() { openTask(); });
    connect(m_channel, &InstanceChannel::newNoteRequested, this, [this]() { m_notes->createNote(); });
#ifdef KYLINLIST_HAVE_DBUS
    m_dbus = new DbusAdapter(m_notes, this);
    QString dbusError;
    if (!m_dbus->registerService(&dbusError))
        qWarning() << "D-Bus:" << dbusError;
#endif
    m_reminders = new ReminderScheduler(m_store, this);
    connect(m_reminders, &ReminderScheduler::reminderTriggered, this, &KylinListApp::showReminder);
    connect(m_store, &TaskStore::taskChanged, this, [this](QString id) {
        const auto popups = m_popups;
        for (const auto& popup : popups) {
            if (!popup || popup->entityId() != id)
                continue;
            if (!reminderPopupValid(m_store, popup))
                popup->close();
        }
    });
    // 归档/取消归档、清单删除等只改清单行的操作不触发 taskChanged，
    // 必须挂在 groupsChanged/tasksReset 上重验全部弹窗，归档清单的弹窗才会可靠关闭。
    const auto revalidateAllPopups = [this]() {
        const auto popups = m_popups;
        for (const auto& popup : popups)
            if (popup && !reminderPopupValid(m_store, popup))
                popup->close();
    };
    connect(m_store, &TaskStore::groupsChanged, this, revalidateAllPopups);
    connect(m_store, &TaskStore::tasksReset, this, revalidateAllPopups);
    QTimer::singleShot(500, m_reminders, &ReminderScheduler::start);
    setupUpdates();
    setupStats();
    if (!startHidden || (!m_isolatedRun && !QSystemTrayIcon::isSystemTrayAvailable()))
        openTask();
    connect(qApp, &QCoreApplication::aboutToQuit, this, &KylinListApp::shutdown);
    if (!m_isolatedRun)
        initializeDefaultAutostart();
    return true;
}
bool KylinListApp::startWeb(QString* error) {
    const QDir binary(QCoreApplication::applicationDirPath());
    QString root = binary.filePath(QStringLiteral("web"));
#ifdef Q_OS_LINUX
    if (!QFileInfo::exists(root + QStringLiteral("/index.html"))) {
        const bool bundle = binary.dirName() == QStringLiteral("kylinlist");
        root = binary.absoluteFilePath(bundle ? QStringLiteral("../../share/kylinlist/web")
                                              : QStringLiteral("../share/kylinlist/web"));
    }
#endif
    m_web = new LocalWebServer(this);
    if (!m_web->start(root, error)) return false;
    auto* api = new WebTaskApi(m_store, m_web);
    api->setDesktopHandler([this](const QString& id, bool open) {
        const Entity task = m_store->entity(id);
        if (task.id.isEmpty()) return false;
        const DesktopNote note = m_store->desktopNote(id);
        if (note.id.isEmpty() && !open) return true;
        return m_store->saveDesktopState(id, task.color,
            task.geometry.isValid() ? task.geometry : ScreenFit::defaultGeometry(m_notes->count()),
            task.zOrder, note.id.isEmpty() ? Settings::instance().defaultLayer() : task.layer, open);
    });
    api->setSettingsHandler([this](const QByteArray& method, const QJsonObject& body, int* status) {
        auto& settings = Settings::instance();
        const auto current = [this, &settings] {
            // Isolated runs neither inspect nor change the real login entry.
            return QJsonObject{{QStringLiteral("settings"), QJsonObject{
                {QStringLiteral("autostart"), !m_isolatedRun && Autostart::isInstalled()},
                {QStringLiteral("autostartWritable"), !m_isolatedRun},
                {QStringLiteral("showCompleted"), settings.showCompleted()},
                {QStringLiteral("showDetails"), settings.showDetails()},
                {QStringLiteral("sidebarHidden"), settings.sidebarHidden()},
                {QStringLiteral("calendarWeeks"), settings.calendarWeeks()}}}};
        };
        if (method == "GET") return current();
        if (body.contains(QStringLiteral("autostart"))) {
            if (m_isolatedRun) {
                *status = 409;
                return QJsonObject{{QStringLiteral("error"), QStringLiteral("隔离预览不会修改真实自启动项。")}};
            }
            QString error;
            if (!Autostart::setEnabled(body.value(QStringLiteral("autostart")).toBool(), &error)) {
                *status = 500;
                return QJsonObject{{QStringLiteral("error"), QStringLiteral("开机自启设置保存失败，请检查系统权限后重试。")}};
            }
            // A successful manual choice must never be undone by first-run defaults.
            settings.setAutostartInitialized(true);
        }
        if (body.contains(QStringLiteral("showCompleted"))) settings.setShowCompleted(body.value(QStringLiteral("showCompleted")).toBool());
        if (body.contains(QStringLiteral("showDetails"))) settings.setShowDetails(body.value(QStringLiteral("showDetails")).toBool());
        if (body.contains(QStringLiteral("sidebarHidden"))) settings.setSidebarHidden(body.value(QStringLiteral("sidebarHidden")).toBool());
        if (body.contains(QStringLiteral("calendarWeeks"))) settings.setCalendarWeeks(body.value(QStringLiteral("calendarWeeks")).toInt());
        settings.sync();
        return current();
    });
    m_web->setHandler([this, api](const QByteArray& method, const QString& path,
                                  const QJsonObject& body, int* status) {
        if (m_restoring || m_shutdown || m_updateBusy || (method != "GET" && !m_notes->flushAll())) {
            *status = 409;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("请等待当前操作完成，检查便签是否已保存后重试。")}};
        }
        return api->handle(method, path, body, status);
    });
    m_web->setUploadHandler([this, api](const QString& path, const QByteArray& body,
                                        const QByteArray& encodedFileName, const QByteArray& revision,
                                        int* status) {
        if (m_restoring || m_shutdown || m_updateBusy || !m_notes->flushAll()) {
            *status = 409;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("请等待当前操作完成，检查便签是否已保存后重试。")}};
        }
        return api->handleUpload(path, body, encodedFileName, revision, status);
    });
    return true;
}

void KylinListApp::openTask(const QString& id, bool quickAdd) {
    if (!m_web || m_shutdown) return;
    QUrl url = m_web->launchUrl(id);
    if (quickAdd) url.setFragment(url.fragment() + QStringLiteral("&quick=1"));
#ifdef Q_OS_LINUX
    // Don't let the bundle's Qt, xcb or input plugins leak into the desktop browser.
    QProcess opener;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const char* key : {"LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QT_QPA_PLATFORM"})
        env.remove(QString::fromLatin1(key));
    opener.setProcessEnvironment(env);
    opener.setProgram(QStringLiteral("xdg-open"));
    opener.setArguments({url.toString(QUrl::FullyEncoded)});
    const bool launched = opener.startDetached();
#else
    const bool launched = QDesktopServices::openUrl(url);
#endif
    if (!launched)
        QMessageBox::warning(nullptr, QStringLiteral("无法打开麒麟清单"),
                             QStringLiteral("请检查默认浏览器设置，再从托盘打开任务。"));
}

void KylinListApp::showToday() {
    if (!m_today) {
        m_today = new TodayWidget(m_store);
        connect(m_today, &TodayWidget::taskOpenRequested, this, [this](const QString& id) { openTask(id); });
    }
    m_today->showNormal();
    m_today->raise();
    m_today->activateWindow();
}

void KylinListApp::showReminder(QString entityId, QString reminderId) {
    const Entity task = m_store->entity(entityId);
    if (task.id.isEmpty() || task.kind != EntityKind::Task || task.deleted || task.status != TaskStatus::Active
        || m_store->isListArchived(task.listId) || reminderId.isEmpty())
        return;
    bool found = false;
    for (const TaskReminder& reminder : task.reminders)
        if (reminder.id == reminderId)
            found = true;
    if (!found)
        return;
    const QString key = reminderPopupKey(entityId, reminderId);
    if (m_popups.value(key)) {
        m_popups[key]->raise();
        return;
    }
    m_tray->notifyReminder(entityId, task.title);
    auto* popup = new ReminderPopup(task, reminderId);
    popup->setWindowIcon(TrayController::trayIcon());
    m_popups.insert(key, popup);
    connect(popup, &QObject::destroyed, this, [this, key, popup]() {
        if (m_popups.value(key) == popup) m_popups.remove(key);
    });
    connect(popup, &ReminderPopup::openRequested, this, [this](const QString& id) { openTask(id); });
    connect(popup, &ReminderPopup::snoozeRequested, this,
            [this, popup](QString, QString reminderId, int minutes) {
                if (m_reminders->snoozeReminder(reminderId, minutes))
                    popup->close();
            });
    connect(popup, &ReminderPopup::completeRequested, this, [this, popup](QString entityId) {
        if (m_notes->flushAll() && m_store->setCompleted(entityId, true))
            popup->close();
    });
    popup->show();
    popup->raise();
    QApplication::alert(popup, 10000);
}
bool KylinListApp::importBackup(const QString& path) {
    if (m_restoring || m_shutdown || !m_store || !m_notes || !m_reminders) return false;
    if (!m_notes->flushAll() || !m_store->endAllSessions()) return false;
    m_restoring = true; m_reminders->stop();
    const auto popups = m_popups;
    for (const auto& popup : popups) if (popup) popup->close();
    m_popups.clear();
    m_notes->setRestoreFrozen(true);
    if (!m_store->importBackup(path)) {
        const QString failure = m_store->lastError();
        m_notes->setRestoreFrozen(false); m_reminders->start();
        m_tray->notify(QStringLiteral("恢复失败，本机数据与附件未改变：") + failure);
        m_restoring = false; return false;
    }
    // A restored row can have the same ID and revision as a pre-restore draft.
    m_web->rotateSession();
    const int restoredCount = m_store->entities().size();
    m_notes->closeAllForRestore(); m_notes->setRestoreFrozen(false);
    m_reminders->reset(); m_reminders->start();
    m_tray->notify(QStringLiteral("覆盖恢复完成：%1 个任务与笔记，旧数据已被替换。").arg(restoredCount));
    m_restoring = false; return true;
}
bool KylinListApp::prepareForExit() {
    if (m_restoring || m_shutdown) return false;
    if ((m_notes && !m_notes->flushAll())
        || (m_store && !m_store->endAllSessions())) {
        if (m_tray) m_tray->notify(QStringLiteral("保存失败，请检查便签后再退出。"));
        return false;
    }
    return true;
}
void KylinListApp::requestQuit() {
    if (prepareForExit())
        QApplication::quit();
}
void KylinListApp::setupUpdates() {
    QString identityError;
    const updates::InstallIdentity identity = updates::readInstallIdentity(&identityError);
    if (!identity.isValid())
        qWarning() << "Update identity:" << identityError;
    m_updateService = new updates::UpdateService(identity, this);
    m_updateService->setBaseUrl(Settings::instance().updateBaseUrl());
    connect(m_updateService, &updates::UpdateService::checkFinished,
            this, &KylinListApp::handleCheckFinished);
    if (!m_isolatedRun && m_updateService->enabled() && m_updateService->identityValid()
        && Settings::instance().updateAutoCheckEnabled()) {
        m_updateService->startAutomaticChecks();
    }
    QTimer::singleShot(300, this, &KylinListApp::evaluatePendingInstall);
}
void KylinListApp::setupStats() {
    m_statsService = new StatsService(m_store, this);
    m_statsService->setBaseUrl(Settings::instance().updateBaseUrl());
    // 隔离运行仍可在统计页查看本机数据，但绝不自动向默认生产地址发测试数据。
    if (!m_isolatedRun && m_statsService->enabled())
        m_statsService->startAutomaticReports();
}
UpdateDialog* KylinListApp::ensureUpdateDialog() {
    if (m_updateDialog) return m_updateDialog.data();
    m_updateDialog = new UpdateDialog(m_updateService, nullptr);
    connect(m_updateDialog, &UpdateDialog::installRequested,
            this, &KylinListApp::requestUpdateInstall);
    connect(m_updateDialog, &UpdateDialog::settingsRequested,
            this, &KylinListApp::openUpdateSettings);
    connect(m_updateDialog, &UpdateDialog::postponeRequested,
            this, &KylinListApp::handleUpdatePostpone);
    return m_updateDialog.data();
}
void KylinListApp::openUpdateCheck() {
    if (!m_updateService) return;
    UpdateDialog* dialog = ensureUpdateDialog();
    // 手动打开：普通交互模式，不显示“暂缓提醒”的自动弹窗文案。
    dialog->setAutomaticPrompt(false);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    m_updateService->checkNow();
}
void KylinListApp::openUpdateSettings() {
    if (!m_updateService) return;
    Settings& settings = Settings::instance();
    UpdateSettingsDialog dialog(settings.updateBaseUrl(), settings.updateAutoCheckEnabled(), nullptr);
    if (dialog.exec() != QDialog::Accepted) return;
    settings.setUpdateBaseUrl(dialog.baseUrl());
    settings.setUpdateAutoCheckEnabled(dialog.autoCheckEnabled());
    settings.sync();
    m_updateService->setBaseUrl(dialog.baseUrl());
    if (m_statsService) {
        m_statsService->setBaseUrl(dialog.baseUrl());
        if (!m_isolatedRun && m_statsService->enabled())
            m_statsService->startAutomaticReports();
    }
    if (!m_isolatedRun && m_updateService->enabled() && m_updateService->identityValid()
        && dialog.autoCheckEnabled()) {
        m_updateService->startAutomaticChecks();
    } else {
        m_updateService->stopAutomaticChecks();
    }
    if (m_updateDialog) m_updateDialog->refresh();
    if (m_tray)
        m_tray->notifyInfo(m_updateService->enabled()
                                      ? QStringLiteral("更新服务器设置已保存。")
                                      : QStringLiteral("已停用更新检查与统计上报。"));
}
void KylinListApp::openStats() {
    if (!m_store) return;
    if (!m_statsDialog)
        m_statsDialog = new StatsDialog(m_store, nullptr);
    m_statsDialog->show();
    m_statsDialog->raise();
    m_statsDialog->activateWindow();
}
void KylinListApp::handleCheckFinished(bool updateAvailable, const QString& message, bool automatic) {
    Q_UNUSED(message);
    Settings& settings = Settings::instance();
    settings.setLastUpdateCheckAt(appNow());
    if (!updateAvailable) return;
    // 每个版本每天至多弹出一次；手动检查已经看到结果时当天也不再自动弹。
    const QString version = m_updateService->manifest().version;
    const QDate today = toAppTime(appNow()).date();
    if (settings.lastUpdateNoticeVersion() == version && settings.lastUpdateNoticeDate() == today)
        return;
    if (!automatic) {
        // 手动检查：结果由更新对话框自己展示，这里只记录提醒去重。
        settings.setLastUpdateNoticeVersion(version);
        settings.setLastUpdateNoticeDate(today);
        return;
    }
    // 自动检查发现新版：暂缓期内完全静默（即使换了新版本也不打断）。
    if (updates::updatePromptPostponed(settings.updatePostponeUntil(), appNow()))
        return;
    if (m_updateDialog && m_updateDialog->isVisible())
        return;  // 用户正开着更新对话框（手动检查在途），不弹第二个窗。
    settings.setLastUpdateNoticeVersion(version);
    settings.setLastUpdateNoticeDate(today);
    UpdateDialog* dialog = ensureUpdateDialog();
    dialog->setAutomaticPrompt(true);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
void KylinListApp::handleUpdatePostpone() {
    // “暂缓提醒”：7 天内自动检查发现新版也不弹窗，到期后恢复自动弹出。
    Settings& settings = Settings::instance();
    settings.setUpdatePostponeUntil(appNow().addDays(updates::UpdatePostponeDays));
    settings.sync();
    if (m_updateDialog)
        m_updateDialog->close();
}
void KylinListApp::requestUpdateInstall(const QString& filePath) {
    if (m_updateBusy || m_shutdown || m_restoring || !m_updateService
        || m_updateService->state() != updates::UpdateService::State::Ready)
        return;
    const updates::UpdateArtifact* artifact = m_updateService->targetArtifact();
    if (!artifact || m_updateService->verifiedFilePath() != filePath) return;
    m_updateBusy = true;
    const auto bail = [this](const QString& message) {
        if (m_tray) m_tray->notify(message);
        m_updateBusy = false;
    };
    if (QMessageBox::question(m_updateDialog, QStringLiteral("安装更新"),
            QStringLiteral("请先保存网页中的草稿并关闭页面。确认退出并安装更新？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        m_updateBusy = false;
        return;
    }
    if (!prepareForExit()) {
        bail(QStringLiteral("部分内容尚未保存成功，本次暂不安装更新。"));
        return;
    }
    // 3) 更新前内容备份（.klb：任务、笔记与附件；不含桌面布局等本机状态）。
    const QString backupDir = dataDirPath() + QStringLiteral("/updates/backups");
    QDir().mkpath(backupDir);
    const QString backupPath = backupDir + QStringLiteral("/kylinlist-update-%1.klb")
                                   .arg(toAppTime(appNow()).toString(QStringLiteral("yyyyMMdd-HHmmss")));
    if (!m_store->exportBackup(backupPath)) {
        bail(QStringLiteral("更新前备份失败，已取消安装：%1").arg(m_store->lastError()));
        return;
    }
    pruneUpdateBackups();
    // 4) 安装前再次核对已下载的安装包。
    QString verifyError;
    if (!updates::verifyInstallerFile(filePath, artifact->size, artifact->sha256, &verifyError)) {
        bail(verifyError);
        return;
    }
    // 5) 记录待安装信息：下次启动按实际版本确认安装结果。
    Settings::PendingInstall pending;
    pending.valid = true;
    pending.version = m_updateService->manifest().version;
    pending.sha256 = artifact->sha256;
    pending.platform = artifact->platform;
    pending.arch = artifact->arch;
    pending.variant = artifact->variant;
    pending.fileName = QFileInfo(filePath).fileName();
    Settings::instance().setPendingInstall(pending);
    Settings::instance().sync();
    // 6) 交给系统安装器；交接成功即退出应用。
    QString handoffError;
    if (!updates::handOffToInstaller(filePath, &handoffError)) {
        bail(handoffError);
        return;
    }
    QApplication::quit();
}
void KylinListApp::evaluatePendingInstall() {
    Settings& settings = Settings::instance();
    const Settings::PendingInstall pending = settings.pendingInstall();
    if (!pending.valid || !m_updateService->identityValid()
        || pending.platform != updates::currentBuildPlatform() || pending.arch != updates::currentBuildArch()
        || pending.variant != m_updateService->installVariant()) return;
    const QString appVersion = QStringLiteral(KYLINLIST_VERSION);
    switch (updates::evaluatePendingInstall(appVersion, pending.version)) {
    case updates::PendingOutcome::Completed: {
        settings.clearPendingInstall();
        settings.sync();
        const QDir cacheDir(dataDirPath() + QStringLiteral("/updates/cache"));
        const QString cached = cacheDir.filePath(pending.fileName);
        if (QFileInfo::exists(cached)
            && updates::verifyInstallerFile(cached, QFileInfo(cached).size(), pending.sha256,
                                            nullptr)) {
            QFile::remove(cached);
        }
        const QString text = QStringLiteral("已成功更新到 %1。").arg(pending.version);
        if (m_tray) m_tray->notifyInfo(text);
        break;
    }
    case updates::PendingOutcome::Superseded:
        settings.clearPendingInstall();
        settings.sync();
        break;
    case updates::PendingOutcome::StillPending: {
        const QString text = QStringLiteral("上次的 %1 更新尚未完成，可从「备份与设置 ▸ 检查更新」重试。")
                                 .arg(pending.version);
        if (m_tray) m_tray->notifyInfo(text);
        break;
    }
    case updates::PendingOutcome::None:
        break;
    }
}
void KylinListApp::pruneUpdateBackups() {
    const QDir dir(dataDirPath() + QStringLiteral("/updates/backups"));
    const QFileInfoList entries = dir.entryInfoList({QStringLiteral("kylinlist-update-*.klb")},
                                                    QDir::Files, QDir::Name);
    const int keep = 3;
    for (int i = 0; i + keep < entries.size(); ++i)
        QFile::remove(entries.at(i).absoluteFilePath());
}
void KylinListApp::initializeDefaultAutostart() {
    // 只有正式安装版默认登记；开发构建、便携版和隔离运行不得写真实自启动。
    if (m_isolatedRun || !m_updateService || !m_updateService->identityValid())
        return;
    const QString variant = m_updateService->installVariant();
    if (variant != QStringLiteral("setup") && variant != QStringLiteral("system-qt")
        && variant != QStringLiteral("bundled-qt"))
        return;
    // 一次性键只在“已安装或本次安装成功”后落盘；失败仅告警、下次再试，
    // 不影响本地功能；之后用户手动关闭自启不会被本逻辑复活。
    Settings& settings = Settings::instance();
    if (settings.autostartInitialized())
        return;
    QString error;
    if (!Autostart::isInstalled() && !Autostart::ensureInstalled(&error)) {
        qWarning() << "Default autostart:"
                   << (error.isEmpty() ? QStringLiteral("登记开机自启失败") : error);
        return;
    }
    settings.setAutostartInitialized(true);
    settings.sync();
}
void KylinListApp::shutdown() {
    if (m_shutdown)
        return;
    m_shutdown = true;
    if (m_reminders)
        m_reminders->stop();
    if (m_statsService)
        m_statsService->stopAutomaticReports();
    delete m_web;
    m_web = nullptr;
    if (m_notes)
        m_notes->flushAll();
    if (m_store)
        m_store->endAllSessions();
    if (m_channel)
        m_channel->close();
    const auto popups = m_popups;
    for (auto popup : popups)
        if (popup)
            delete popup.data();
    m_popups.clear();
    delete m_today.data();
    delete m_statsDialog.data();
    delete m_updateDialog.data();
    delete m_tray;
    m_tray = nullptr;
    delete m_notes;
    m_notes = nullptr;
    delete m_reminders;
    m_reminders = nullptr;
    delete m_statsService;
    m_statsService = nullptr;
    delete m_store;
    m_store = nullptr;
    delete m_updateService;
    m_updateService = nullptr;
    Settings::instance().sync();
    Database::instance().close();
}
}  // namespace kl
