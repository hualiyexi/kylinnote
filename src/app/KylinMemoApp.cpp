#include "QtCompat.h"
#include "KylinMemoApp.h"
#include "../db/Database.h"
#include "../platform/Autostart.h"
#include "../platform/InstanceChannel.h"
#include "../platform/UpdateJob.h"
#include "../ui/ReminderPopup.h"
#include "../ui/StatsDialog.h"
#include "../ui/TodayWidget.h"
#include "../localweb/LocalWebServer.h"
#include "../platform/ScreenFit.h"
#include "Branding.h"
#include "WebTaskApi.h"
#include <QDesktopServices>
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonObject>
#include <QJsonValue>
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
#include "updates/InstallCoordinator.h"
#include "updates/InstallIdentity.h"
#include "updates/UpdateService.h"
#include "../platform/UpdateInstaller.h"
#ifdef KYLINMEMO_HAVE_DBUS
#include "DbusAdapter.h"
#endif
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
#include <cmath>
namespace kl {
namespace {
// 时间线视图已删除，只剩列表与看板；`view` 与 `mode` 两个字段都只接受这两个值。
const QStringList &viewModes()
{
    static const QStringList modes{QStringLiteral("list"), QStringLiteral("board")};
    return modes;
}

// 旧的 active `timeline` 或未知 mode 在读取时回退为 `list`，并沿用列表视图自己的分组与排序。
// 这里只整理响应副本，从不回写存储的原始偏好。
QString readableViewMode(const QJsonValue &value)
{
    return value.toString() == QLatin1String("board") ? QStringLiteral("board") : QStringLiteral("list");
}

QJsonObject readableViewPreference(const QJsonObject &preference)
{
    QJsonObject views;
    const QJsonObject raw = preference.value(QStringLiteral("views")).toObject();
    for (const QString &view : viewModes()) {
        const QJsonValue options = raw.value(view);
        if (options.isObject()) views.insert(view, options);
    }
    QJsonObject result{{QStringLiteral("mode"), readableViewMode(preference.value(QStringLiteral("mode")))}};
    if (!views.isEmpty()) result.insert(QStringLiteral("views"), views);
    return result;
}

QJsonObject handleViewPreferences(const TaskStore& store, const QByteArray& method,
                                  const QJsonObject& body, int* status)
{
    auto& settings = Settings::instance();
    const QJsonObject preferences = settings.viewPreferences();
    if (method == "GET") {
        // 只读：不整理存储，也不触发任何写入。
        QJsonObject readable;
        for (auto it = preferences.constBegin(); it != preferences.constEnd(); ++it)
            readable.insert(it.key(), readableViewPreference(it.value().toObject()));
        return {{QStringLiteral("preferences"), readable}};
    }
    const auto badRequest = [status] {
        *status = 400;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("清单视图设置无效。")}};
    };
    if (method != "PUT" || body.size() < 3) return badRequest();
    static const QStringList orders{QStringLiteral("default"), QStringLiteral("date"), QStringLiteral("priority"),
                                    QStringLiteral("created"), QStringLiteral("title")};
    static const QStringList groups{QStringLiteral("default"), QStringLiteral("none"), QStringLiteral("list"),
                                    QStringLiteral("section"), QStringLiteral("date"), QStringLiteral("priority")};
    static const QStringList builtins{QStringLiteral("all"), QStringLiteral("today"), QStringLiteral("tomorrow"),
        QStringLiteral("week"), QStringLiteral("starred"), QStringLiteral("desktop"), QStringLiteral("notes"),
        QStringLiteral("completed"), QStringLiteral("abandoned"), QStringLiteral("trash"), QStringLiteral("day")};
    const QString scope = body.value(QStringLiteral("scope")).toString();
    const QString view = body.value(QStringLiteral("view")).toString();
    bool knownScope = builtins.contains(scope);
    if (scope.startsWith(QLatin1String("list:")) && isUuid(scope.mid(5))) {
        for (const auto& list : store.lists()) if (list.id == scope.mid(5)) knownScope = true;
    } else if (scope.startsWith(QLatin1String("folder:")) && isUuid(scope.mid(7))) {
        for (const auto& folder : store.folders()) if (folder.id == scope.mid(7)) knownScope = true;
    }
    if (!knownScope || !viewModes().contains(view)) return badRequest();
    // 基于原始存储合并：只写分组/排序时保留已有的（可能是旧 timeline 的）mode，不主动重写历史偏好。
    QJsonObject preference = preferences.value(scope).toObject();
    QJsonObject views = preference.value(QStringLiteral("views")).toObject();
    QJsonObject current = views.value(view).toObject();
    for (auto it = body.constBegin(); it != body.constEnd(); ++it) {
        const QString field = it.key();
        if (field == QLatin1String("scope") || field == QLatin1String("view")) continue;
        const QString value = it.value().toString();
        if (field == QLatin1String("mode") && viewModes().contains(value)) preference.insert(field, value);
        else if ((field == QLatin1String("order") && orders.contains(value))
                 || (field == QLatin1String("group") && groups.contains(value))) current.insert(field, value);
        else return badRequest();
    }
    if (!current.isEmpty()) views.insert(view, current);
    if (!views.isEmpty()) preference.insert(QStringLiteral("views"), views);
    QJsonObject updated = preferences;
    updated.insert(scope, preference);
    if (!settings.setViewPreferences(updated)) {
        *status = 500;
        return {{QStringLiteral("error"), QStringLiteral("清单视图设置保存失败。")}};
    }
    return {{QStringLiteral("preference"), readableViewPreference(preference)}};
}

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

bool isHandshakeRoute(const QString &path)
{
    return path == QLatin1String("/api/v1/update/handshake/poll")
        || path == QLatin1String("/api/v1/update/handshake/ack")
        || path == QLatin1String("/api/v1/update/handshake/leave")
        || path == QLatin1String("/api/v1/update/handshake/cancel");
}

bool validWorkspaceWidth(const QJsonValue &value, int minValue, int maxValue)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (number != std::floor(number)) return false;
    if (number == 0) return true;  // 0 表示恢复默认宽度
    return number >= minValue && number <= maxValue;
}

void showPlainBox(QMessageBox::Icon icon, QWidget *parent, const QString &title,
                  const QString &text)
{
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}
}
KylinMemoApp::KylinMemoApp(QObject* parent) : QObject(parent) {
    m_installCoordinator = new updates::InstallCoordinator(this);
    configureInstallCoordinator();
}
KylinMemoApp::~KylinMemoApp() {
    shutdown();
}
bool KylinMemoApp::init(QString* error, bool startHidden, bool isolatedRun) {
    m_isolatedRun = isolatedRun || !kl::envString("KYLINMEMO_DATA_DIR").isEmpty();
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
    connect(m_tray, &TrayController::quitRequested, this, &KylinMemoApp::requestQuit);
    connect(m_tray, &TrayController::todayRequested, this, &KylinMemoApp::showToday);
    connect(m_tray, &TrayController::statsRequested, this, &KylinMemoApp::openStats);
    connect(m_tray, &TrayController::updateRequested, this, &KylinMemoApp::openUpdateCheck);
    connect(m_tray, &TrayController::backupRequested, this, [this]() {
        const QString path = QFileDialog::getSaveFileName(nullptr, QStringLiteral("导出备份"),
            QStringLiteral("kylinmemo.klb"), Branding::displayName() + QStringLiteral("备份 (*.klb)"));
        if (path.isEmpty()) return;
        if (!m_notes->flushAll() || !m_store->exportBackup(path))
            QMessageBox::warning(nullptr, QStringLiteral("备份失败"), m_store->lastError());
        else m_tray->notifyInfo(QStringLiteral("备份已导出"));
    });
    connect(m_tray, &TrayController::restoreRequested, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(nullptr, QStringLiteral("覆盖恢复"),
            QString(), Branding::displayName() + QStringLiteral("备份 (*.klb)"));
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
    restoreTodayWidgetOnStartup();
    m_channel = new InstanceChannel(this);
    QString ipcError;
    if (!m_channel->listen(&ipcError))
        qWarning() << "Instance channel:" << ipcError;
    connect(m_channel, &InstanceChannel::showAllRequested, this, [this]() { openTask(); });
    connect(m_channel, &InstanceChannel::newNoteRequested, this, [this]() { m_notes->createNote(); });
#ifdef KYLINMEMO_HAVE_DBUS
    m_dbus = new DbusAdapter(m_notes, this);
    QString dbusError;
    if (!m_dbus->registerService(&dbusError))
        qWarning() << "D-Bus:" << dbusError;
#endif
    m_reminders = new ReminderScheduler(m_store, this);
    connect(m_reminders, &ReminderScheduler::reminderTriggered, this, &KylinMemoApp::showReminder);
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
    connect(qApp, &QCoreApplication::aboutToQuit, this, &KylinMemoApp::shutdown);
    if (!m_isolatedRun)
        initializeDefaultAutostart();
    return true;
}
bool KylinMemoApp::startWeb(QString* error) {
    const QDir binary(QCoreApplication::applicationDirPath());
    QString root = binary.filePath(QStringLiteral("web"));
#ifdef Q_OS_LINUX
    if (!QFileInfo::exists(root + QStringLiteral("/index.html"))) {
        const bool bundle = binary.dirName() == QStringLiteral("kylinmemo");
        root = binary.absoluteFilePath(bundle ? QStringLiteral("../../share/kylinmemo/web")
                                              : QStringLiteral("../share/kylinmemo/web"));
    }
#endif
    m_web = new LocalWebServer(this);
    // 冻结期写入门禁（在 LocalWebServer 分发前拦截所有非 GET 非握手请求）：
    // 放行所有 GET（含品牌、宽度、快照只读）与握手接口，其余写请求返回 false 由服务器回 409。
    m_web->setWriteGate([this](const QByteArray& method, const QString& path) {
        if (!m_installCoordinator || !m_installCoordinator->isFrozen()) return true;
        if (method == "GET") return true;
        return isHandshakeRoute(path);
    });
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
                {QStringLiteral("calendarWeeks"), settings.calendarWeeks()},
                {QStringLiteral("avatarChoice"), settings.avatarChoice()}}}};
        };
        if (method == "GET") return current();
        if (body.contains(QStringLiteral("avatarChoice"))
            && !profileavatar::isValidChoice(body.value(QStringLiteral("avatarChoice")).toString())) {
            *status = 400;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("头像选项无效。")}};
        }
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
        if (body.contains(QStringLiteral("avatarChoice"))) settings.setAvatarChoice(body.value(QStringLiteral("avatarChoice")).toString());
        settings.sync();
        return current();
    });
    api->setAvatarChoiceResetHandler([this]() {
        auto& settings = Settings::instance();
        settings.setAvatarChoice(profileavatar::defaultChoice());
        settings.sync();
    });
    m_web->setHandler([this, api](const QByteArray& method, const QString& path,
                                  const QJsonObject& body, int* status) {
        // 品牌资料：只读 GET，不调便签 flush，冻结期也可读取。
        if (path == QLatin1String("/api/v1/profile/brand")) {
            if (method != "GET") {
                *status = 405;
                return QJsonObject{{QStringLiteral("error"), QStringLiteral("仅支持 GET。")}};
            }
            return Branding::webProfile();
        }
        if (path == QLatin1String("/api/v1/workspace-widths"))
            return handleWorkspaceWidths(method, body, status);
        if (path.startsWith(QLatin1String("/api/v1/update/")))
            return handleUpdateRoute(method, path, body, status);
        // 传输层 setWriteGate 之外再做一层 handler 内冻结保护（覆盖直接调用 handler 的场景）。
        if (method != "GET" && m_installCoordinator && m_installCoordinator->isFrozen()) {
            *status = 409;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("正在准备更新安装，写入已冻结，请稍候。")}};
        }
        // The view preference endpoint changes local presentation only. In particular,
        // it must work without saving, validating, or closing another editor's draft.
        if (path == QLatin1String("/api/v1/view-preferences"))
            return handleViewPreferences(*m_store, method, body, status);
        if (m_restoring || m_shutdown || m_updateBusy || (method != "GET" && !m_notes->flushAll())) {
            *status = 409;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("请等待当前操作完成，检查便签是否已保存后重试。")}};
        }
        return api->handle(method, path, body, status);
    });
    m_web->setUploadHandler([this, api](const QString& path, const QByteArray& body,
                                        const QByteArray& encodedFileName, const QByteArray& revision,
                                        int* status) {
        if (m_restoring || m_shutdown || m_updateBusy
            || (m_installCoordinator && m_installCoordinator->isFrozen())
            || !m_notes->flushAll()) {
            *status = 409;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("请等待当前操作完成，检查便签是否已保存后重试。")}};
        }
        return api->handleUpload(path, body, encodedFileName, revision, status);
    });
    return true;
}

void KylinMemoApp::openTask(const QString& id, bool quickAdd) {
    if (!m_web || m_shutdown) return;
    QUrl url = m_web->launchUrl(id);
    if (quickAdd) url.setFragment(url.fragment() + QStringLiteral("&quick=1"));
#ifdef Q_OS_LINUX
    // Don't let inherited Qt plugin/library paths leak into the desktop browser.
    // /usr/bin/env -u works on old system Qt (QProcess::startDetached instance
    // overload with a custom environment is not available in Qt 5.5).
    QString envProgram = QStringLiteral("/usr/bin/env");
    if (!QFileInfo(envProgram).isExecutable()) envProgram = QStringLiteral("/bin/env");
    const QStringList envArgs{
        QStringLiteral("-u"), QStringLiteral("LD_LIBRARY_PATH"),
        QStringLiteral("-u"), QStringLiteral("QT_PLUGIN_PATH"),
        QStringLiteral("-u"), QStringLiteral("QT_QPA_PLATFORM_PLUGIN_PATH"),
        QStringLiteral("-u"), QStringLiteral("QT_QPA_PLATFORM"),
        QStringLiteral("xdg-open"), url.toString(QUrl::FullyEncoded)
    };
    const bool launched = QFileInfo(envProgram).isExecutable()
        && QProcess::startDetached(envProgram, envArgs, QStringLiteral("/"));
#else
    const bool launched = QDesktopServices::openUrl(url);
#endif
    if (!launched)
        QMessageBox::warning(nullptr, QStringLiteral("无法打开") + Branding::displayName(),
                             QStringLiteral("请检查默认浏览器设置，再从托盘打开任务。"));
}

TodayWidget* KylinMemoApp::ensureTodayWidget() {
    if (m_today)
        return m_today.data();
    if (!m_store || m_shutdown)
        return nullptr;
    m_today = new TodayWidget(m_store);
    connect(m_today, &TodayWidget::taskOpenRequested, this, [this](const QString& id) { openTask(id); });
    connect(m_today, &TodayWidget::presentationChanged, this, [this]() {
        if (m_todayRestoring)
            return;
        scheduleTodayPersist();
    });
    connect(m_today, &TodayWidget::closed, this, [this]() {
        if (m_shutdown || m_todayRestoring)
            return;
        if (m_todaySaveTimer)
            m_todaySaveTimer->stop();
        persistTodayPresentation(true, false, true);
    });

    Settings& settings = Settings::instance();
    const QString scope = settings.desktopWidgetScope();
    const QRect savedGeometry = settings.desktopWidgetGeometry();
    const bool showCompleted = settings.desktopWidgetShowCompleted();
    QSize minimumSize = m_today->minimumSize();
    if (minimumSize.width() <= 0 || minimumSize.height() <= 0) {
        minimumSize = m_today->minimumSizeHint();
        if (minimumSize.width() <= 0 || minimumSize.height() <= 0)
            minimumSize = QSize(MinWidth, MinHeight);
    }
    const bool hasSavedGeometry = savedGeometry.isValid()
        && savedGeometry.width() > 0 && savedGeometry.height() > 0;
    const QRect sourceGeometry = hasSavedGeometry ? savedGeometry : m_today->geometry();
    const QRect fittedGeometry = ScreenFit::fitWindow(sourceGeometry, minimumSize);

    // 还原阶段不能把程序化的范围/几何变更写回设备设置。
    const bool previousRestoring = m_todayRestoring;
    m_todayRestoring = true;
    m_today->restorePresentation(scope, fittedGeometry, showCompleted);
    m_todayRestoring = previousRestoring;
    m_todayRestoredGeometry = m_today->geometry();
    // 历史几何被屏幕夹紧时，保留用户原始保存值，直到用户再次主动移动/缩放。
    m_todayGeometryRestoreSuppressed = hasSavedGeometry
        && m_todayRestoredGeometry != savedGeometry;
    return m_today.data();
}

void KylinMemoApp::restoreTodayWidgetOnStartup() {
    if (!m_store || m_shutdown)
        return;
    if (!Settings::instance().desktopWidgetOpen())
        return;
    TodayWidget* widget = ensureTodayWidget();
    if (!widget)
        return;
    // 启动恢复不抢焦点，也不在还原过程中写回设置。
    const bool previousRestoring = m_todayRestoring;
    m_todayRestoring = true;
    widget->setAttribute(Qt::WA_ShowWithoutActivating, true);
    widget->show();
    m_todayRestoring = previousRestoring;
    if (m_todayGeometryRestoreSuppressed)
        m_todayRestoredGeometry = widget->geometry();
    QTimer::singleShot(0, widget, [widget]() {
        widget->setAttribute(Qt::WA_ShowWithoutActivating, false);
    });
}

void KylinMemoApp::scheduleTodayPersist() {
    if (!m_todaySaveTimer) {
        m_todaySaveTimer = new QTimer(this);
        m_todaySaveTimer->setSingleShot(true);
        m_todaySaveTimer->setInterval(SaveDebounceMs);
        connect(m_todaySaveTimer, &QTimer::timeout, this, [this]() {
            persistTodayPresentation(false, false, true);
        });
    }
    m_todaySaveTimer->start();
}

void KylinMemoApp::persistTodayPresentation(bool writeOpen, bool open, bool syncNow) {
    if (!m_today)
        return;
    Settings& settings = Settings::instance();
    bool changed = false;
    const QString scope = m_today->scopeKey().trimmed();
    if (!scope.isEmpty() && settings.desktopWidgetScope() != scope) {
        settings.setDesktopWidgetScope(scope);
        changed = true;
    }
    const bool showCompleted = m_today->showCompleted();
    if (settings.desktopWidgetShowCompleted() != showCompleted) {
        settings.setDesktopWidgetShowCompleted(showCompleted);
        changed = true;
    }
    const QRect geometry = m_today->geometry();
    if (geometry.isValid() && geometry.width() > 0 && geometry.height() > 0
        && !(m_todayGeometryRestoreSuppressed && geometry == m_todayRestoredGeometry)) {
        if (m_todayGeometryRestoreSuppressed)
            m_todayGeometryRestoreSuppressed = false;
        if (settings.desktopWidgetGeometry() != geometry) {
            settings.setDesktopWidgetGeometry(geometry);
            changed = true;
        }
    }
    if (writeOpen && settings.desktopWidgetOpen() != open) {
        settings.setDesktopWidgetOpen(open);
        changed = true;
    }
    if (changed || syncNow)
        settings.sync();
}

void KylinMemoApp::showToday() {
    if (!m_store || m_shutdown || m_restoring
        || (m_installCoordinator && m_installCoordinator->isFrozen()))
        return;
    const bool created = !m_today;
    TodayWidget* widget = ensureTodayWidget();
    if (!widget)
        return;
    const bool previousRestoring = m_todayRestoring;
    if (created)
        m_todayRestoring = true;
    widget->setAttribute(Qt::WA_ShowWithoutActivating, false);
    widget->showNormal();
    if (created)
        m_todayRestoring = previousRestoring;
    if (m_todayGeometryRestoreSuppressed)
        m_todayRestoredGeometry = widget->geometry();
    widget->raiseTemporarily();
    persistTodayPresentation(true, true, true);
}

void KylinMemoApp::showReminder(QString entityId, QString reminderId) {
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
bool KylinMemoApp::importBackup(const QString& path) {
    if (m_restoring || m_shutdown || !m_store || !m_notes || !m_reminders) return false;
    if (m_installCoordinator && m_installCoordinator->isActive()) {
        if (m_tray) m_tray->notify(QStringLiteral("正在准备更新安装，暂时不能恢复备份。"));
        return false;
    }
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
bool KylinMemoApp::prepareForExit() {
    if (m_restoring || m_shutdown) return false;
    if ((m_notes && !m_notes->flushAll())
        || (m_store && !m_store->endAllSessions())) {
        if (m_tray) m_tray->notify(QStringLiteral("保存失败，请检查便签后再退出。"));
        return false;
    }
    return true;
}
void KylinMemoApp::requestQuit() {
    if (m_installCoordinator && m_installCoordinator->isActive())
        m_installCoordinator->abortForShutdown();
    if (prepareForExit())
        QApplication::quit();
}
void KylinMemoApp::setupUpdates() {
    QString identityError;
    const updates::InstallIdentity identity = updates::readInstallIdentity(&identityError);
    if (!identity.isValid())
        qWarning() << "Update identity:" << identityError;
    m_updateService = new updates::UpdateService(identity, this);
    m_updateService->setBaseUrl(Settings::instance().updateBaseUrl());
    connect(m_updateService, &updates::UpdateService::checkFinished,
            this, &KylinMemoApp::handleCheckFinished);
    if (!m_isolatedRun && m_updateService->enabled() && m_updateService->identityValid()
        && Settings::instance().updateAutoCheckEnabled()) {
        m_updateService->startAutomaticChecks();
    }
    // 只有 init 全部成功（数据库打开、TaskStore 加载、本地 Web 服务就绪）后事件循环才会触发这里；
    // 启动初始化失败绝不进入 pending/缓存/助手目录清理，保证失败现场与数据不被抹掉。
    QTimer::singleShot(300, this, &KylinMemoApp::evaluatePendingInstall);
}
void KylinMemoApp::setupStats() {
    m_statsService = new StatsService(m_store, this);
    m_statsService->setBaseUrl(Settings::instance().updateBaseUrl());
    // 隔离运行仍可在统计页查看本机数据，但绝不自动向默认生产地址发测试数据。
    if (!m_isolatedRun && m_statsService->enabled())
        m_statsService->startAutomaticReports();
}
UpdateDialog* KylinMemoApp::ensureUpdateDialog() {
    if (m_updateDialog) return m_updateDialog.data();
    m_updateDialog = new UpdateDialog(m_updateService, nullptr);
    connect(m_updateDialog, &UpdateDialog::installRequested,
            this, &KylinMemoApp::requestUpdateInstall);
    connect(m_updateDialog, &UpdateDialog::settingsRequested,
            this, &KylinMemoApp::openUpdateSettings);
    connect(m_updateDialog, &UpdateDialog::postponeRequested,
            this, &KylinMemoApp::handleUpdatePostpone);
    // 保存确认阶段用户主动关闭更新对话框视为取消本次安装，不退出应用。
    connect(m_updateDialog, &QDialog::rejected, this, [this]() {
        if (m_installCoordinator
            && m_installCoordinator->phase() == updates::InstallCoordinator::Phase::Saving) {
            int status = 0;
            m_installCoordinator->cancel(
                QJsonObject{{QStringLiteral("handshakeId"), m_installCoordinator->handshakeId()}},
                &status);
        }
    });
    return m_updateDialog.data();
}
void KylinMemoApp::openUpdateCheck() {
    if (!m_updateService) return;
    UpdateDialog* dialog = ensureUpdateDialog();
    // 手动打开：普通交互模式，不显示“暂缓提醒”的自动弹窗文案。
    dialog->setAutomaticPrompt(false);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    if (!m_installCoordinator || !m_installCoordinator->isActive())
        m_updateService->checkNow();
}
void KylinMemoApp::openUpdateSettings() {
    if (!m_updateService) return;
    Settings& settings = Settings::instance();
    UpdateSettingsDialog dialog(settings.updateBaseUrl(), settings.updateAutoCheckEnabled(),
                                settings.updateAutoDownloadEnabled(), nullptr);
    if (dialog.exec() != QDialog::Accepted) return;
    settings.setUpdateBaseUrl(dialog.baseUrl());
    settings.setUpdateAutoCheckEnabled(dialog.autoCheckEnabled());
    settings.setUpdateAutoDownloadEnabled(dialog.autoDownloadEnabled());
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
void KylinMemoApp::openStats() {
    if (!m_store) return;
    if (!m_statsDialog)
        m_statsDialog = new StatsDialog(m_store, nullptr);
    m_statsDialog->show();
    m_statsDialog->raise();
    m_statsDialog->activateWindow();
}
void KylinMemoApp::handleCheckFinished(bool updateAvailable, const QString& message, bool automatic) {
    Q_UNUSED(message);
    Settings& settings = Settings::instance();
    settings.setLastUpdateCheckAt(appNow());
    if (!updateAvailable) return;
    // 可选的后台预下载（默认关闭）：仅自动检查发现新版本时后台下载安装包，
    // 绝不自动确认或启动安装；暂缓弹窗/今日已提醒/已开对话框只抑制弹窗，不抑制后台下载。
    // 下载失败静默留在 Failed 状态供手动重试，不弹窗轰炸，本地任务始终优先。
    if (automatic && settings.updateAutoDownloadEnabled()
        && m_updateService->state() == updates::UpdateService::State::UpdateAvailable
        && (!m_installCoordinator || !m_installCoordinator->isActive())) {
        m_updateService->download();
    }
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
    if (m_installCoordinator && m_installCoordinator->isActive())
        return;  // 安装确认进行中不弹新的自动提醒窗口。
    settings.setLastUpdateNoticeVersion(version);
    settings.setLastUpdateNoticeDate(today);
    UpdateDialog* dialog = ensureUpdateDialog();
    dialog->setAutomaticPrompt(true);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
void KylinMemoApp::handleUpdatePostpone() {
    // “暂缓提醒”：7 天内自动检查发现新版也不弹窗，到期后恢复自动弹出。
    Settings& settings = Settings::instance();
    settings.setUpdatePostponeUntil(appNow().addDays(updates::UpdatePostponeDays));
    settings.sync();
    if (m_updateDialog)
        m_updateDialog->close();
}

QJsonObject KylinMemoApp::handleWorkspaceWidths(const QByteArray& method,
                                                const QJsonObject& body, int* status) {
    auto& settings = Settings::instance();
    const auto current = [&settings] {
        return QJsonObject{{QStringLiteral("sidebar"), settings.sidebarWidth()},
                           {QStringLiteral("detail"), settings.detailWidth()}};
    };
    if (method == "GET") {
        *status = 200;
        return current();
    }
    // 与 update freeze 一致：冻结期拒绝写（setWriteGate 已在传输层拦截，这里再保护直接调用）。
    if (m_restoring || m_shutdown || (m_installCoordinator && m_installCoordinator->isFrozen())) {
        *status = 409;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("正在准备更新安装，写入已冻结，请稍候。")}};
    }
    if (method != "PUT") {
        *status = 405;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("仅支持 GET 或 PUT。")}};
    }
    if (body.isEmpty()) {
        *status = 400;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("至少提供 sidebar 或 detail 一项。")}};
    }
    for (auto it = body.constBegin(); it != body.constEnd(); ++it) {
        if (it.key() != QLatin1String("sidebar") && it.key() != QLatin1String("detail")) {
            *status = 400;
            return QJsonObject{{QStringLiteral("error"), QStringLiteral("不支持字段：") + it.key()}};
        }
    }
    // 先全部校验再写入，保证任何字段非法时一个值都不落盘。
    if (body.contains(QStringLiteral("sidebar"))
        && !validWorkspaceWidth(body.value(QStringLiteral("sidebar")), 180, 420)) {
        *status = 400;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("sidebar 须为整数 0 或 180..420。")}};
    }
    if (body.contains(QStringLiteral("detail"))
        && !validWorkspaceWidth(body.value(QStringLiteral("detail")), 326, 640)) {
        *status = 400;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("detail 须为整数 0 或 326..640。")}};
    }
    if (body.contains(QStringLiteral("sidebar")))
        settings.setSidebarWidth(body.value(QStringLiteral("sidebar")).toInt());
    if (body.contains(QStringLiteral("detail")))
        settings.setDetailWidth(body.value(QStringLiteral("detail")).toInt());
    settings.sync();
    *status = 200;
    return current();
}

QJsonObject KylinMemoApp::handleUpdateRoute(const QByteArray& method, const QString& path,
                                            const QJsonObject& body, int* status) {
    if (!isHandshakeRoute(path)) {
        *status = 404;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("更新接口不存在。")}};
    }
    if (method != "POST") {
        *status = 405;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("握手接口仅支持 POST。")}};
    }
    if (!m_installCoordinator) {
        *status = 503;
        return QJsonObject{{QStringLiteral("error"), QStringLiteral("更新服务尚未就绪。")}};
    }
    if (path == QLatin1String("/api/v1/update/handshake/poll"))
        return m_installCoordinator->poll(body, status);
    if (path == QLatin1String("/api/v1/update/handshake/ack"))
        return m_installCoordinator->ack(body, status);
    if (path == QLatin1String("/api/v1/update/handshake/leave"))
        return m_installCoordinator->leave(body, status);
    return m_installCoordinator->cancel(body, status);
}

bool KylinMemoApp::verifyManagedUserBundleRoot(QString* error) const {
#ifdef Q_OS_LINUX
    QString root = QDir::homePath() + QStringLiteral("/.local/opt/kylinmemo");
    if (m_isolatedRun && !kl::envString("KYLINMEMO_UPDATE_USER_ROOT").isEmpty())
        root = kl::envString("KYLINMEMO_UPDATE_USER_ROOT");
    const QString cleanRoot = QDir::cleanPath(root);
    const QString canonicalRoot = QFileInfo(cleanRoot).canonicalFilePath();
    const QString canonicalExe = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    const bool ok = !canonicalRoot.isEmpty() && !canonicalExe.isEmpty()
        && canonicalExe.startsWith(canonicalRoot + QStringLiteral("/versions/"))
        && QFileInfo(cleanRoot + QStringLiteral("/current")).isSymLink()
        && QFileInfo(cleanRoot + QStringLiteral("/versions")).isDir()
        && QFileInfo(cleanRoot + QStringLiteral("/.kylinmemo-managed")).isFile();
    if (!ok && error)
        *error = QStringLiteral("当前用户级程序不在标准受管目录（%1）内，将改为展示安装包手动安装。").arg(cleanRoot);
    return ok;
#else
    if (error) *error = QStringLiteral("当前平台不是 Linux 用户级安装");
    return false;
#endif
}

void KylinMemoApp::restartAutomaticUpdateChecksIfAllowed() {
    if (!m_updateService || m_isolatedRun || m_shutdown) return;
    if (m_updateService->enabled() && m_updateService->identityValid()
        && Settings::instance().updateAutoCheckEnabled()
        && (!m_installCoordinator || !m_installCoordinator->isActive())) {
        m_updateService->startAutomaticChecks();
    }
}

void KylinMemoApp::configureInstallCoordinator() {
    if (!m_installCoordinator) return;
    updates::InstallCoordinator::Hooks hooks;
    hooks.localSave = [this](QString* error) -> bool {
        if (m_shutdown || m_restoring || !m_notes || !m_store) {
            if (error) *error = QStringLiteral("应用当前状态不允许保存数据");
            return false;
        }
        if (!m_notes->flushAll() || !m_store->endAllSessions()) {
            if (error) *error = QStringLiteral("桌面便签或编辑会话保存失败，请检查后再重试");
            return false;
        }
        return true;
    };
    hooks.freezeUi = [this]() {
        if (m_reminders) m_reminders->stop();
        for (auto it = m_popups.begin(); it != m_popups.end(); ++it) {
            if (it.value()) it.value()->close();
        }
        m_popups.clear();
        if (m_notes) m_notes->setRestoreFrozen(true);
        // 更新备份阶段禁用仍可见的小组件交互，但不改变其打开/关闭状态。
        if (m_today) m_today->setEnabled(false);
    };
    hooks.unfreezeUi = [this]() {
        if (m_notes) m_notes->setRestoreFrozen(false);
        if (m_today) m_today->setEnabled(true);
        if (m_reminders && !m_shutdown) m_reminders->start();
    };
    hooks.exportBackup = [this](const QString&, QString* backupPathOut, QString* error) -> bool {
        if (!m_store) {
            if (error) *error = QStringLiteral("本地数据库未就绪");
            return false;
        }
        const QString backupDir = dataDirPath() + QStringLiteral("/updates/backups");
        if (!QDir().mkpath(backupDir)) {
            if (error) *error = QStringLiteral("无法创建备份目录：%1").arg(backupDir);
            return false;
        }
        const QString stamp = toAppTime(appNow()).toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
        QString path = backupDir + QStringLiteral("/kylinmemo-update-%1.klb").arg(stamp);
        for (int i = 1; QFileInfo::exists(path) && i < 1000; ++i)
            path = backupDir + QStringLiteral("/kylinmemo-update-%1-%2.klb").arg(stamp).arg(i);
        if (!m_store->exportBackup(path) || QFileInfo(path).size() <= 0) {
            QFile::remove(path);
            if (error) *error = m_store->lastError().isEmpty()
                ? QStringLiteral("备份文件未能写入或为空") : m_store->lastError();
            return false;
        }
        pruneUpdateBackups();
        if (backupPathOut) *backupPathOut = path;
        return true;
    };
    // verifyPackage 留空 -> 使用 InstallCoordinator 内置严格验包（大小/SHA-256/魔数/后缀/tar 预检）。
    hooks.prepareJobPaths = [this](updates::UpdateJob* job, QString* error) -> bool {
        if (!job) return false;
        job->dataDir = QDir::cleanPath(dataDirPath());
        job->lockFilePath = QDir::cleanPath(QDir(job->dataDir).filePath(QStringLiteral(".kylinmemo.lock")));
        job->relaunch = true;
        if (job->kind == QStringLiteral("user-bundle")) {
            if (!verifyManagedUserBundleRoot(error)) return false;
            QString root = QDir::homePath() + QStringLiteral("/.local/opt/kylinmemo");
            if (m_isolatedRun && !kl::envString("KYLINMEMO_UPDATE_USER_ROOT").isEmpty())
                root = kl::envString("KYLINMEMO_UPDATE_USER_ROOT");
            job->installDir = QDir::cleanPath(root);
        } else if (job->kind == QStringLiteral("setup")) {
            QString dir = QFileInfo(QCoreApplication::applicationDirPath()).canonicalFilePath();
            if (dir.isEmpty()) dir = QCoreApplication::applicationDirPath();
            job->installDir = QDir::cleanPath(dir);
        } else {
            if (error) *error = QStringLiteral("该安装形式不使用独立助手任务");
            return false;
        }
        return true;
    };
    hooks.savePendingSettings = [](const updates::UpdateJob& job, QString* error) -> bool {
        Settings::PendingInstall pending;
        pending.valid = true;
        pending.version = job.targetVersion;
        pending.sha256 = job.packageSha256;
        pending.platform = job.platform;
        pending.arch = job.arch;
        pending.variant = job.variant;
        pending.fileName = QFileInfo(job.packagePath).fileName();
        Settings& settings = Settings::instance();
        settings.setPendingInstall(pending);
        settings.sync();
        const Settings::PendingInstall check = settings.pendingInstall();
        if (!check.valid || check.version != pending.version || check.sha256 != pending.sha256) {
            if (error) *error = QStringLiteral("待安装记录写入后校验不一致");
            return false;
        }
        return true;
    };
    hooks.clearPendingSettings = []() {
        Settings::instance().clearPendingInstall();
        Settings::instance().sync();
    };
    hooks.launchHelper = [](const updates::UpdateJob& job, const QString& jobFilePath,
                            QString* error) -> bool {
        return updates::launchStandaloneHelper(job, jobFilePath, error);
    };
    hooks.launchExternal = [](const QString& packagePath,
                              updates::InstallCoordinator::HandoffMode mode,
                              QString* error) -> bool {
        if (mode == updates::InstallCoordinator::HandoffMode::ExternalDeb)
            return updates::handOffToInstaller(packagePath, error);
        return updates::revealPackageInFileManager(packagePath, error);
    };
    hooks.requestQuit = [this]() {
        if (!m_shutdown) QApplication::quit();
    };
    hooks.openBrowser = [this]() {
        if (!m_shutdown && m_web) openTask();
    };
    m_installCoordinator->setHooks(hooks);

    connect(m_installCoordinator, &updates::InstallCoordinator::failed, this,
            [this](const QString& message) {
        restartAutomaticUpdateChecksIfAllowed();
        if (m_tray) m_tray->notifyInfo(message);
        if (!m_isolatedRun && QGuiApplication::platformName() != QLatin1String("offscreen")) {
            showPlainBox(QMessageBox::Warning, m_updateDialog,
                         QStringLiteral("更新安装已取消"), message);
        } else {
            qWarning() << "Update install cancelled:" << message;
        }
        if (m_updateDialog) m_updateDialog->refresh();
    });
    connect(m_installCoordinator, &updates::InstallCoordinator::manualInstallReady, this,
            [this](const QString& message) {
        restartAutomaticUpdateChecksIfAllowed();
        if (m_tray) m_tray->notifyInfo(QStringLiteral("更新安装包已准备，请手动完成安装。"));
        if (!m_isolatedRun && QGuiApplication::platformName() != QLatin1String("offscreen")) {
            showPlainBox(QMessageBox::Information, m_updateDialog,
                         QStringLiteral("手动完成安装"), message);
        } else {
            qWarning() << "Manual update reveal:" << message;
        }
        if (m_updateDialog) m_updateDialog->refresh();
    });
}

void KylinMemoApp::requestUpdateInstall(const QString& filePath) {
    if (m_updateBusy || m_shutdown || m_restoring || !m_updateService
        || !m_installCoordinator
        || m_updateService->state() != updates::UpdateService::State::Ready)
        return;
    if (m_installCoordinator->isActive()) {
        if (m_tray) m_tray->notifyInfo(QStringLiteral("更新安装确认正在进行，请稍候。"));
        return;
    }
    const updates::UpdateArtifact* artifact = m_updateService->targetArtifact();
    if (!artifact || m_updateService->verifiedFilePath() != filePath || filePath.isEmpty())
        return;
    updates::PackageKind kind;
    if (!updates::packageKindForVariant(artifact->platform, artifact->variant, &kind)) {
        showPlainBox(QMessageBox::Warning, m_updateDialog, QStringLiteral("无法安装更新"),
                     QStringLiteral("安装包形式与当前安装不匹配。"));
        return;
    }
    updates::InstallCoordinator::HandoffMode requestedMode =
        updates::InstallCoordinator::HandoffMode::ManualReveal;
    if (kind == updates::PackageKind::UserBundleTar || kind == updates::PackageKind::WindowsSetup)
        requestedMode = updates::InstallCoordinator::HandoffMode::StandaloneHelper;
    else if (kind == updates::PackageKind::Deb)
        requestedMode = updates::InstallCoordinator::HandoffMode::ExternalDeb;

    bool userRootOk = true;
    if (requestedMode == updates::InstallCoordinator::HandoffMode::StandaloneHelper
        && kind == updates::PackageKind::UserBundleTar) {
        userRootOk = verifyManagedUserBundleRoot(nullptr);
    }
    const bool willManual = kind == updates::PackageKind::WindowsZip
        || requestedMode == updates::InstallCoordinator::HandoffMode::ManualReveal
        || !userRootOk;

    QString prompt;
    if (willManual) {
        prompt = QStringLiteral(
            "本次不会自动执行安装包，也不会退出程序。\n"
            "确认后将先让浏览器页面确认保存草稿，再做本地备份、校验安装包并打开文件所在位置供你核对后手动安装。\n"
            "是否继续？");
    } else if (requestedMode == updates::InstallCoordinator::HandoffMode::ExternalDeb) {
        prompt = QStringLiteral(
            "确认后将先让已打开的浏览器页面确认保存草稿，随后冻结写入、备份并核对安装包，"
            "再打开系统 deb 安装程序（需你在系统授权窗口确认），交接成功后退出本程序。\n"
            "若浏览器未在规定时间内确认，安装会中止且本程序不退出。是否继续？");
    } else {
        prompt = QStringLiteral(
            "确认后将先让已打开的浏览器页面确认保存草稿，随后冻结写入、备份并严格校验安装包，"
            "交给独立安装助手自动完成安装并重新启动程序。\n"
            "若保存失败、浏览器确认超时或校验未通过，安装会中止且本程序不退出。是否继续？");
    }
    QMessageBox confirm(QMessageBox::Question, QStringLiteral("安装更新"), prompt,
                        QMessageBox::Yes | QMessageBox::No, m_updateDialog);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::No);
    confirm.exec();
    if (confirm.standardButton(confirm.clickedButton()) != QMessageBox::Yes)
        return;  // 用户未确认前绝不冻结、绝不写 pending、绝不退出。

    m_updateService->stopAutomaticChecks();
    QString error;
    if (!m_installCoordinator->beginInstall(filePath, *artifact, m_updateService->manifest().version,
                                            kind, requestedMode, m_updateService->downloadUrl(),
                                            true, &error)) {
        restartAutomaticUpdateChecksIfAllowed();
        showPlainBox(QMessageBox::Warning, m_updateDialog,
                     QStringLiteral("无法开始安装更新"), error);
    }
}

void KylinMemoApp::cleanupUpdateJobDirectory(const QString& jobId) {
    if (!updates::isHexJobId(jobId)) return;
    const QString dataDir = QDir::cleanPath(dataDirPath());
    const QString dirPath = updates::expectedHelperWorkDir(dataDir, jobId);
    const QFileInfo info(dirPath);
    const QString jobsRoot = QDir(dataDir).filePath(QStringLiteral("updates/jobs"));
    if (info.exists() && info.isDir() && !info.isSymLink()
        && updates::isSamePath(QDir::cleanPath(info.absolutePath()), QDir::cleanPath(jobsRoot))) {
        QDir(dirPath).removeRecursively();
    }
    updates::ActiveJobPointer pointer;
    const QString activePath = updates::activeJobPointerPath(dataDir);
    if (updates::readActiveJobPointer(dataDir, &pointer) && pointer.jobId == jobId
        && !QFileInfo(activePath).isSymLink()) {
        QFile::remove(activePath);
    }
}

void KylinMemoApp::evaluatePendingInstall() {
    // 本函数只在 init 成功之后由事件循环触发：启动初始化失败时不会清理任何 pending/缓存/助手目录。
    const QString dataDir = QDir::cleanPath(dataDirPath());
    const QString jobsRoot = QDir(dataDir).filePath(QStringLiteral("updates/jobs"));
    // 顺手清理已结束（done=true）或已超过 24 小时的孤儿助手目录，避免临时副本无限累积。
    for (const QFileInfo& entry : QDir(jobsRoot).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (entry.isSymLink() || !updates::isHexJobId(entry.fileName())) continue;
        bool done = false;
        const bool hasResult = updates::readHelperResultForJob(
            entry.absoluteFilePath(), entry.fileName(), &done, nullptr, nullptr, nullptr);
        const qint64 ageSec = entry.lastModified().secsTo(QDateTime::currentDateTime());
        if ((hasResult && done) || ageSec > 24 * 3600)
            QDir(entry.absoluteFilePath()).removeRecursively();
    }

    Settings& settings = Settings::instance();
    const Settings::PendingInstall pending = settings.pendingInstall();
    if (!pending.valid || !m_updateService || !m_updateService->identityValid()
        || pending.platform != updates::currentBuildPlatform() || pending.arch != updates::currentBuildArch()
        || pending.variant != m_updateService->installVariant()) return;

    auto removeCachedIfVerified = [&]() {
        const QDir cacheDir(dataDirPath() + QStringLiteral("/updates/cache"));
        // pending.fileName 必须只是文件名，禁止任何路径分隔符。
        if (pending.fileName.isEmpty() || pending.fileName.contains(QLatin1Char('/'))
            || pending.fileName.contains(QLatin1Char('\\')) || pending.fileName == QLatin1String(".."))
            return;
        const QString cached = cacheDir.filePath(pending.fileName);
        if (QFileInfo::exists(cached) && !QFileInfo(cached).isSymLink()
            && updates::verifyInstallerFile(cached, QFileInfo(cached).size(), pending.sha256,
                                            nullptr)) {
            QFile::remove(cached);
        }
        const QString partPath = cached + QStringLiteral(".part");
        if (QFileInfo::exists(partPath) && !QFileInfo(partPath).isSymLink())
            QFile::remove(partPath);
    };

    const QString appVersion = QStringLiteral(KYLINMEMO_VERSION);
    switch (updates::evaluatePendingInstall(appVersion, pending.version)) {
    case updates::PendingOutcome::Completed: {
        settings.clearPendingInstall();
        settings.sync();
        removeCachedIfVerified();
        updates::ActiveJobPointer active;
        if (updates::readActiveJobPointer(dataDir, &active))
            cleanupUpdateJobDirectory(active.jobId);
        const QString text = QStringLiteral("已成功更新到 %1。").arg(pending.version);
        if (m_tray) m_tray->notifyInfo(text);
        break;
    }
    case updates::PendingOutcome::Superseded: {
        settings.clearPendingInstall();
        settings.sync();
        updates::ActiveJobPointer active;
        if (updates::readActiveJobPointer(dataDir, &active))
            cleanupUpdateJobDirectory(active.jobId);
        break;
    }
    case updates::PendingOutcome::StillPending: {
        QString text = QStringLiteral("上次的 %1 更新尚未完成，可从「备份与设置 ▸ 检查更新」重试。")
                           .arg(pending.version);
        updates::ActiveJobPointer active;
        if (updates::readActiveJobPointer(dataDir, &active)) {
            bool done = false, ok = false;
            QString helperMessage;
            if (updates::readHelperResultForJob(active.helperWorkDir, active.jobId,
                                               &done, &ok, nullptr, &helperMessage) && done) {
                // 助手已退出（写了终态 result.json）：临时助手副本不再被占用，可安全清理。
                cleanupUpdateJobDirectory(active.jobId);
                if (!ok && !helperMessage.isEmpty()) {
                    text = QStringLiteral("上次的 %1 更新未完成：%2（可从「备份与设置 ▸ 检查更新」重试）")
                               .arg(pending.version, helperMessage.left(200));
                }
            }
        }
        if (m_tray) m_tray->notifyInfo(text);
        break;
    }
    case updates::PendingOutcome::None:
        break;
    }
}
void KylinMemoApp::pruneUpdateBackups() {
    const QDir dir(dataDirPath() + QStringLiteral("/updates/backups"));
    const QFileInfoList entries = dir.entryInfoList({QStringLiteral("kylinmemo-update-*.klb")},
                                                    QDir::Files, QDir::Name);
    const int keep = 3;
    for (int i = 0; i + keep < entries.size(); ++i)
        QFile::remove(entries.at(i).absoluteFilePath());
}
void KylinMemoApp::initializeDefaultAutostart() {
    // 只有正式安装版默认登记；开发构建、便携版和隔离运行不得写真实自启动。
    if (m_isolatedRun || !m_updateService || !m_updateService->identityValid())
        return;
    const QString variant = m_updateService->installVariant();
    if (variant != QStringLiteral("setup") && variant != QStringLiteral("system-qt"))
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
void KylinMemoApp::shutdown() {
    if (m_shutdown)
        return;
    m_shutdown = true;
    if (m_installCoordinator)
        m_installCoordinator->abortForShutdown();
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
    if (m_todaySaveTimer)
        m_todaySaveTimer->stop();
    if (m_today) {
        m_todayRestoring = false;
        persistTodayPresentation(true, m_today->isVisible(), true);
    }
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
