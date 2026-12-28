#include "InstallCoordinator.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QRandomGenerator>

namespace kl {
namespace updates {
namespace {

constexpr int DefaultHandshakeTimeoutMs = 30000;

QJsonObject errorJson(const QString &message)
{
    return QJsonObject{{QStringLiteral("error"), message}};
}

} // namespace

InstallCoordinator::InstallCoordinator(QObject *parent)
    : QObject(parent)
{
    const QByteArray envTimeout = qgetenv("KYLINLIST_UPDATE_HANDSHAKE_TIMEOUT_MS");
    if (!envTimeout.isEmpty()) {
        bool ok = false;
        const int parsed = QString::fromLatin1(envTimeout).toInt(&ok);
        if (ok && parsed >= 100 && parsed <= 120000) m_timeoutMs = parsed;
    }
    m_timeoutTimer.setSingleShot(true);
    m_settleTimer.setSingleShot(true);
    m_commitTimer.setSingleShot(true);
    m_browserTimer.setSingleShot(true);
    connect(&m_timeoutTimer, &QTimer::timeout, this, &InstallCoordinator::handleTimeout);
    connect(&m_settleTimer, &QTimer::timeout, this, &InstallCoordinator::handleSettleTimeout);
    connect(&m_commitTimer, &QTimer::timeout, this, &InstallCoordinator::runCommit);
    connect(&m_browserTimer, &QTimer::timeout, this, &InstallCoordinator::handleBrowserFallback);
}

InstallCoordinator::~InstallCoordinator()
{
    abortForShutdown();
}

void InstallCoordinator::setHooks(const Hooks &hooks)
{
    m_hooks = hooks;
}

void InstallCoordinator::setTimeoutMs(int ms)
{
    if (ms >= 100) m_timeoutMs = ms;
}

void InstallCoordinator::setPresenceWindowMs(int ms)
{
    if (ms >= 0) m_presenceWindowMs = ms;
}

void InstallCoordinator::setQuietWindowMs(int ms)
{
    if (ms >= 0) m_quietWindowMs = ms;
}

void InstallCoordinator::setCommitDelayMs(int ms)
{
    if (ms >= 0) m_commitDelayMs = ms;
}

void InstallCoordinator::setBrowserFallbackDelayMs(int ms)
{
    if (ms >= 0) m_browserFallbackDelayMs = ms;
}

bool InstallCoordinator::validClientId(const QString &clientId)
{
    if (clientId.size() < 8 || clientId.size() > 64) return false;
    for (const QChar ch : clientId) {
        const ushort u = ch.unicode();
        if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
              || (u >= '0' && u <= '9') || u == '-'))
            return false;
    }
    return true;
}

QString InstallCoordinator::defaultError(const QString &error, const QString &fallback)
{
    return error.trimmed().isEmpty() ? fallback : error.trimmed().left(400);
}

void InstallCoordinator::resetRunBookkeeping()
{
    m_frozen = false;
    m_uiFrozen = false;
    m_pendingSaved = false;
    m_jobFilesWritten = false;
    m_settling = false;
    m_jobFilePath.clear();
    m_job = UpdateJob();
}

QJsonObject InstallCoordinator::stateJson(const QString &clientId) const
{
    QString phaseText;
    switch (m_phase) {
    case Phase::Idle: phaseText = QStringLiteral("idle"); break;
    case Phase::Saving: phaseText = QStringLiteral("saving"); break;
    case Phase::Committing: phaseText = QStringLiteral("committing"); break;
    case Phase::Failed: phaseText = QStringLiteral("failed"); break;
    }
    const bool active = isActive();
    const bool acknowledged = (m_phase == Phase::Saving || m_phase == Phase::Committing)
        && !clientId.isEmpty() && m_acked.contains(clientId);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool timing = m_phase == Phase::Saving;
    QJsonObject obj;
    obj.insert(QStringLiteral("active"), active);
    obj.insert(QStringLiteral("phase"), phaseText);
    obj.insert(QStringLiteral("handshakeId"), m_handshakeId);
    obj.insert(QStringLiteral("targetVersion"), m_targetVersion);
    obj.insert(QStringLiteral("variant"), m_variant);
    obj.insert(QStringLiteral("packageKind"), m_packageKind);
    obj.insert(QStringLiteral("deadlineAtMs"), timing ? static_cast<double>(m_deadlineMs) : 0.0);
    obj.insert(QStringLiteral("remainingMs"),
               timing ? static_cast<double>(qMax<qint64>(0, m_deadlineMs - now)) : 0.0);
    obj.insert(QStringLiteral("acknowledged"), acknowledged);
    obj.insert(QStringLiteral("participantCount"), m_participants.size());
    obj.insert(QStringLiteral("ackedCount"), m_acked.size());
    obj.insert(QStringLiteral("freezeWrites"), m_frozen);
    obj.insert(QStringLiteral("settling"), m_phase == Phase::Saving && m_settling);
    obj.insert(QStringLiteral("message"), m_message);
    return obj;
}

bool InstallCoordinator::beginInstall(const QString &packagePath, const UpdateArtifact &artifact,
                                      const QString &targetVersion, PackageKind kind,
                                      HandoffMode requestedMode, const QUrl &sourceUrl,
                                      bool focusBrowserIfNone, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (isActive()) return fail(QStringLiteral("已有更新安装流程正在进行，请稍候"));
    if (packagePath.isEmpty()) return fail(QStringLiteral("未指定已下载的安装包"));
    if (!isStrictVersionString(targetVersion)) return fail(QStringLiteral("目标版本号不合法"));
    PackageKind expectedKind;
    if (!packageKindForVariant(artifact.platform, artifact.variant, &expectedKind)
        || expectedKind != kind)
        return fail(QStringLiteral("安装包类型与安装形式不匹配"));
    if (artifact.packageVersion != targetVersion)
        return fail(QStringLiteral("安装包版本与目标版本不一致"));
    if (artifact.size < 0 || !isHex64String(artifact.sha256))
        return fail(QStringLiteral("安装包大小或 SHA-256 不合法"));

    HandoffMode mode = requestedMode;
    // 内网可信边界模型：配置的内网 HTTP 与 HTTPS 均可自动交接（不按中间人威胁建模），
    // 但下载端拒绝一切 3xx 重定向，并在交接前后多次核对大小、SHA-256、魔数与包内身份/版本。
    if (requestedMode == HandoffMode::StandaloneHelper) {
        if (kind != PackageKind::UserBundleTar && kind != PackageKind::WindowsSetup)
            return fail(QStringLiteral("该安装形式不支持独立助手自动安装"));
    } else if (requestedMode == HandoffMode::ExternalDeb) {
        if (kind != PackageKind::Deb)
            return fail(QStringLiteral("只有 deb 安装形式可交给系统 deb 安装器"));
    }

    resetRunBookkeeping();
    m_packagePath = packagePath;
    m_sourceUrl = sourceUrl;
    m_artifact = artifact;
    m_kind = kind;
    m_packageKind = packageKindName(kind);
    m_variant = artifact.variant;
    m_targetVersion = targetVersion;
    m_mode = mode;
    m_focusBrowserIfNone = focusBrowserIfNone;
    m_browserOpened = false;
    m_message.clear();

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // 已登记的 dirty:true 页绝不因 presenceWindow 过期排除；其余取最近 presenceWindowMs 内活跃页。
    for (auto it = m_registered.constBegin(); it != m_registered.constEnd(); ++it) {
        if (it.value().dirty || now - it.value().lastSeenMs <= m_presenceWindowMs)
            m_participants.insert(it.key());
    }

    quint32 randomWords[4] = {0, 0, 0, 0};
    QRandomGenerator::system()->fillRange(randomWords, 4);
    m_handshakeId = QString::fromLatin1(
        QByteArray(reinterpret_cast<const char *>(randomWords), sizeof(randomWords)).toHex());

    m_phase = Phase::Saving;
    m_deadlineMs = now + m_timeoutMs;
    m_timeoutTimer.start(m_timeoutMs);
    if (m_focusBrowserIfNone && m_hooks.openBrowser)
        m_browserTimer.start(m_browserFallbackDelayMs);
    maybeAdvanceSettle();
    emit stateChanged();
    if (error) error->clear();
    return true;
}

QJsonObject InstallCoordinator::poll(const QJsonObject &body, int *httpStatus)
{
    auto setStatus = [httpStatus](int value) { if (httpStatus) *httpStatus = value; };
    expireIfNeeded();
    const QJsonValue clientValue = body.value(QStringLiteral("clientId"));
    const QString clientId = clientValue.isString() ? clientValue.toString() : QString();
    if (!validClientId(clientId)) {
        setStatus(400);
        return errorJson(QStringLiteral("clientId 格式无效"));
    }
    if (body.contains(QStringLiteral("dirty")) && !body.value(QStringLiteral("dirty")).isBool()) {
        setStatus(400);
        return errorJson(QStringLiteral("dirty 必须是布尔值"));
    }

    const bool dirtyProvided = body.contains(QStringLiteral("dirty"));
    const bool dirtyValue = body.value(QStringLiteral("dirty")).toBool(false);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    RegisteredClient entry = m_registered.value(clientId);
    entry.lastSeenMs = now;
    if (dirtyProvided) entry.dirty = dirtyValue;
    m_registered.insert(clientId, entry);

    bool changed = false;
    bool restartSettle = false;
    if (m_phase == Phase::Saving) {
        if (!m_participants.contains(clientId)) {
            m_participants.insert(clientId);
            // 新页加入观察窗：需由 maybeAdvanceSettle(true) 重置观察窗计时，必须等它也确认。
            restartSettle = true;
            changed = true;
        }
        if (entry.dirty) {
            // 已确认页又变脏：撤销其确认，要求重新保存并 ack。
            if (m_acked.remove(clientId)) changed = true;
            if (m_settling) {
                m_settling = false;
                m_settleTimer.stop();
                changed = true;
            }
        }
        // 注意：普通 poll（已在参与者中且无状态变化）绝不能重置观察窗计时，
        // 否则页面每 400ms 轮询会让观察窗永远走不完而超时。
        maybeAdvanceSettle(restartSettle);
    }
    setStatus(200);
    QJsonObject result = stateJson(clientId);
    if (changed) emit stateChanged();
    return result;
}

QJsonObject InstallCoordinator::ack(const QJsonObject &body, int *httpStatus)
{
    auto setStatus = [httpStatus](int value) { if (httpStatus) *httpStatus = value; };
    expireIfNeeded();
    const QJsonValue clientValue = body.value(QStringLiteral("clientId"));
    const QJsonValue handshakeValue = body.value(QStringLiteral("handshakeId"));
    const QJsonValue okValue = body.value(QStringLiteral("ok"));
    if (!clientValue.isString() || !validClientId(clientValue.toString())
        || !handshakeValue.isString() || handshakeValue.toString().isEmpty()
        || !okValue.isBool()
        || (body.contains(QStringLiteral("message")) && !body.value(QStringLiteral("message")).isString())) {
        setStatus(400);
        return errorJson(QStringLiteral("ack 请求字段格式无效"));
    }
    const QString clientId = clientValue.toString();
    if (m_phase != Phase::Saving) {
        setStatus(409);
        return errorJson(m_phase == Phase::Failed && !m_message.isEmpty()
                             ? QStringLiteral("本次更新确认已结束：%1").arg(m_message)
                             : QStringLiteral("当前没有等待保存的更新确认"));
    }
    if (handshakeValue.toString() != m_handshakeId) {
        setStatus(409);
        return errorJson(QStringLiteral("更新确认会话已变更"));
    }

    const bool ok = okValue.toBool();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_participants.insert(clientId);
    RegisteredClient entry = m_registered.value(clientId);
    entry.lastSeenMs = now;
    m_registered.insert(clientId, entry);

    if (!ok) {
        const QString clientMessage = body.value(QStringLiteral("message")).toString().trimmed().left(200);
        const QString message = clientMessage.isEmpty()
            ? QStringLiteral("浏览器页面报告草稿保存失败，已取消安装，应用未退出。")
            : QStringLiteral("浏览器页面保存草稿失败（%1），已取消安装，应用未退出。").arg(clientMessage);
        abortToFailed(message);
        setStatus(200);
        return stateJson(clientId);
    }

    const bool newlyAcked = !m_acked.contains(clientId);
    m_acked.insert(clientId);
    entry.dirty = false;
    m_registered.insert(clientId, entry);
    maybeAdvanceSettle(newlyAcked);
    setStatus(200);
    QJsonObject result = stateJson(clientId);
    emit stateChanged();
    return result;
}

QJsonObject InstallCoordinator::leave(const QJsonObject &body, int *httpStatus)
{
    auto setStatus = [httpStatus](int value) { if (httpStatus) *httpStatus = value; };
    expireIfNeeded();
    const QJsonValue clientValue = body.value(QStringLiteral("clientId"));
    const QJsonValue dirtyValue = body.value(QStringLiteral("dirty"));
    if (!clientValue.isString() || !validClientId(clientValue.toString())
        || !dirtyValue.isBool()) {
        setStatus(400);
        return errorJson(QStringLiteral("leave 需要合法的 clientId 与布尔 dirty"));
    }
    const QString clientId = clientValue.toString();
    const bool dirty = dirtyValue.toBool();
    bool changed = false;
    if (dirty) {
        // 非干净离开绝不移除注册或参与资格，只保留“脏”标记以防漏确认。
        RegisteredClient entry = m_registered.value(clientId);
        entry.lastSeenMs = QDateTime::currentMSecsSinceEpoch();
        entry.dirty = true;
        m_registered.insert(clientId, entry);
        if (m_phase == Phase::Saving) {
            if (!m_participants.contains(clientId)) changed = true;
            m_participants.insert(clientId);
            if (m_acked.remove(clientId)) changed = true;
            if (m_settling) { m_settling = false; m_settleTimer.stop(); changed = true; }
            maybeAdvanceSettle();
        }
    } else {
        // 显式干净信号在一个原子步骤里清除 dirty、注销并移出未确认 participants。
        m_registered.remove(clientId);
        if (m_phase == Phase::Saving && m_participants.contains(clientId)
            && !m_acked.contains(clientId)) {
            m_participants.remove(clientId);
            changed = true;
            // 参与者集合发生变化：从当前时刻重新度过安静观察窗。
            maybeAdvanceSettle(true);
        }
    }
    setStatus(200);
    QJsonObject result = stateJson(clientId);
    if (changed) emit stateChanged();
    return result;
}

QJsonObject InstallCoordinator::cancel(const QJsonObject &body, int *httpStatus)
{
    auto setStatus = [httpStatus](int value) { if (httpStatus) *httpStatus = value; };
    const QJsonValue handshakeValue = body.value(QStringLiteral("handshakeId"));
    if (!handshakeValue.isString() || handshakeValue.toString().isEmpty()) {
        setStatus(400);
        return errorJson(QStringLiteral("handshakeId 不能为空"));
    }
    if (m_phase != Phase::Saving || handshakeValue.toString() != m_handshakeId) {
        setStatus(409);
        return errorJson(QStringLiteral("当前没有可取消的对应更新确认会话"));
    }
    m_timeoutTimer.stop();
    m_settleTimer.stop();
    m_commitTimer.stop();
    m_browserTimer.stop();
    m_phase = Phase::Idle;
    m_settling = false;
    m_frozen = false;
    m_message.clear();
    m_participants.clear();
    m_acked.clear();
    setStatus(200);
    QJsonObject result = stateJson(body.value(QStringLiteral("clientId")).toString());
    emit stateChanged();
    return result;
}

void InstallCoordinator::expireIfNeeded()
{
    if (m_phase != Phase::Saving) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now >= m_deadlineMs) {
        abortToFailed(QStringLiteral("浏览器确认保存超时，已取消安装，应用未退出。"));
    } else {
        m_timeoutTimer.start(static_cast<int>(m_deadlineMs - now));
    }
}

void InstallCoordinator::handleTimeout()
{
    expireIfNeeded();
}

void InstallCoordinator::maybeAdvanceSettle(bool restartTimer)
{
    if (m_phase != Phase::Saving) return;
    bool allAcked = !m_participants.isEmpty();
    for (const QString &client : m_participants) {
        if (!m_acked.contains(client)) { allAcked = false; break; }
    }
    if (allAcked) {
        // 已在观察窗中且成员/确认状态未变化（restartTimer=false）时不重启计时：
        // 页面周期性 poll 不能阻止安静观察窗结束。
        if (!m_settling || restartTimer) {
            m_settling = true;
            m_settleTimer.start(m_quietWindowMs);
        }
    } else {
        m_settling = false;
        m_settleTimer.stop();
    }
}

void InstallCoordinator::handleSettleTimeout()
{
    if (m_phase != Phase::Saving) return;
    m_settling = false;
    bool allAcked = !m_participants.isEmpty();
    for (const QString &client : m_participants) {
        if (!m_acked.contains(client)) { allAcked = false; break; }
    }
    if (!allAcked) return;
    // 到达提交点：立刻冻结写入，稍后异步执行备份/验包，让 ack/poll 响应先送达浏览器。
    m_phase = Phase::Committing;
    m_frozen = true;
    m_timeoutTimer.stop();
    m_settleTimer.stop();
    m_browserTimer.stop();
    emit stateChanged();
    m_commitTimer.start(m_commitDelayMs);
}

void InstallCoordinator::handleBrowserFallback()
{
    if (m_phase != Phase::Saving || m_browserOpened) return;
    // 只在当前没有任何参与页时兜底唤起一次浏览器，绝不盲开新 tab。
    // 已登记但已过活跃窗口且非脏的旧页不算参与页；脏页永不过期（始终在 participants 中）。
    if (!m_participants.isEmpty()) return;
    m_browserOpened = true;
    if (m_hooks.openBrowser) m_hooks.openBrowser();
}

void InstallCoordinator::cleanupJobArtifacts()
{
    if (m_jobFilesWritten) {
        removeUpdateJobFiles(m_job);
        m_jobFilesWritten = false;
    }
    if (m_pendingSaved) {
        if (m_hooks.clearPendingSettings) m_hooks.clearPendingSettings();
        m_pendingSaved = false;
    }
}

void InstallCoordinator::abortToFailed(const QString &message)
{
    m_timeoutTimer.stop();
    m_settleTimer.stop();
    m_commitTimer.stop();
    m_browserTimer.stop();
    if (m_uiFrozen && m_hooks.unfreezeUi) m_hooks.unfreezeUi();
    m_uiFrozen = false;
    m_frozen = false;
    m_settling = false;
    cleanupJobArtifacts();
    m_participants.clear();
    m_acked.clear();
    m_phase = Phase::Failed;
    m_message = message.left(600);
    emit stateChanged();
    emit failed(m_message);
}

void InstallCoordinator::completeHandoffAndQuit(const QString &message)
{
    // 保持冻结直到进程退出，避免备份后、退出前又有写入进入。
    m_timeoutTimer.stop();
    m_settleTimer.stop();
    m_commitTimer.stop();
    m_browserTimer.stop();
    m_settling = false;
    m_frozen = true;
    m_message = message;
    emit stateChanged();
    if (m_hooks.requestQuit) m_hooks.requestQuit();
    else QCoreApplication::quit();
}

void InstallCoordinator::runCommit()
{
    if (m_phase != Phase::Committing || !m_frozen) return;
    QString error;
    QString backupPath;

    // 1) 本地数据落盘（必须在 freezeUi 的 setRestoreFrozen(true) 之前做 flush）。
    if (m_hooks.localSave && !m_hooks.localSave(&error)) {
        abortToFailed(QStringLiteral("本地数据保存失败，已取消安装：%1")
                          .arg(defaultError(error, QStringLiteral("请检查便签是否已保存"))));
        return;
    }

    // 2) 冻结桌面便签与提醒等 UI 侧写入。
    if (m_hooks.freezeUi) m_hooks.freezeUi();
    m_uiFrozen = true;

    // 3) 更新前 .klb 内容备份。
    if (m_hooks.exportBackup) {
        if (!m_hooks.exportBackup(m_packagePath, &backupPath, &error)
            || backupPath.trimmed().isEmpty()) {
            abortToFailed(QStringLiteral("更新前备份失败，已取消安装：%1")
                              .arg(defaultError(error, QStringLiteral("未能生成有效备份文件"))));
            return;
        }
    }

    // 4) 严格验证包（大小、SHA-256、普通非链接文件、扩展名与魔数；Linux 用户包另做 tar 预检）。
    bool verified = false;
    if (m_hooks.verifyPackage) {
        verified = m_hooks.verifyPackage(m_packagePath, m_artifact, m_kind, &error);
    } else {
        verified = verifyPackageFile(m_packagePath, m_artifact.size, m_artifact.sha256, m_kind, &error);
        if (verified && m_kind == PackageKind::UserBundleTar) {
            verified = checkUserBundleTarArchive(m_packagePath, m_targetVersion,
                                                 m_artifact.arch, 120000, &error);
        }
    }
    if (!verified) {
        abortToFailed(QStringLiteral("安装包校验失败，已取消安装：%1")
                          .arg(defaultError(error, QStringLiteral("安装包校验未通过"))));
        return;
    }

    // 5) 准备任务与 PendingInstall 记录（helper 模式先生效 job.json + active 指针）。
    UpdateJob job;
    job.jobId = m_handshakeId;
    job.kind = m_packageKind;
    job.targetVersion = m_targetVersion;
    job.platform = m_artifact.platform;
    job.arch = m_artifact.arch;
    job.variant = m_artifact.variant;
    job.packagePath = m_packagePath;
    job.packageSize = m_artifact.size;
    job.packageSha256 = m_artifact.sha256;
    job.oldPid = static_cast<qint64>(QCoreApplication::applicationPid());
    job.sourceUrl = m_sourceUrl.toString();

    if (m_mode == HandoffMode::StandaloneHelper) {
        if (!m_hooks.prepareJobPaths || !m_hooks.prepareJobPaths(&job, &error)) {
            abortToFailed(QStringLiteral("无法准备安装任务目录：%1")
                              .arg(defaultError(error, QStringLiteral("任务路径不可用"))));
            return;
        }
        job.helperWorkDir = expectedHelperWorkDir(job.dataDir, job.jobId);
        // 先记录归属再写文件：即使写 job.json 成功而 active 指针失败，中止清理也能准确找到目录。
        m_job = job;
        m_jobFilesWritten = true;
        if (!writeUpdateJobFiles(job, &m_jobFilePath, &error)) {
            abortToFailed(QStringLiteral("无法写入安装任务文件：%1")
                              .arg(defaultError(error, QStringLiteral("写入失败"))));
            return;
        }
    }

    // 同理：先标记已进入 pending 保存尝试，任何失败统一走 clearPendingSettings 回滚。
    m_pendingSaved = true;
    if (m_hooks.savePendingSettings && !m_hooks.savePendingSettings(job, &error)) {
        abortToFailed(QStringLiteral("无法保存更新安装状态：%1")
                          .arg(defaultError(error, QStringLiteral("设置保存失败"))));
        return;
    }

    // 6) 交接。只有交接回调返回 true 才允许退出（ManualReveal 永不退出）。
    if (m_mode == HandoffMode::StandaloneHelper) {
        if (!m_hooks.launchHelper || !m_hooks.launchHelper(m_job, m_jobFilePath, &error)) {
            abortToFailed(QStringLiteral("无法启动独立安装助手，已取消安装：%1")
                              .arg(defaultError(error, QStringLiteral("助手进程未能启动"))));
            return;
        }
        completeHandoffAndQuit(QStringLiteral("已交给独立安装助手，应用即将退出。"));
        return;
    }
    if (m_mode == HandoffMode::ExternalDeb) {
        if (!m_hooks.launchExternal
            || !m_hooks.launchExternal(m_packagePath, m_mode, &error)) {
            abortToFailed(defaultError(error, QStringLiteral("无法启动系统 deb 安装程序，已取消安装")));
            return;
        }
        completeHandoffAndQuit(QStringLiteral("已交给系统安装程序，应用即将退出。"));
        return;
    }

    // ManualReveal：只展示文件供核对后手动安装，保留 PendingInstall 供下次启动核对版本。
    if (!m_hooks.launchExternal || !m_hooks.launchExternal(m_packagePath, m_mode, &error)) {
        abortToFailed(defaultError(error, QStringLiteral("无法打开安装包所在位置，已取消操作")));
        return;
    }
    if (m_uiFrozen && m_hooks.unfreezeUi) m_hooks.unfreezeUi();
    m_uiFrozen = false;
    m_frozen = false;
    m_settling = false;
    m_phase = Phase::Idle;
    if (m_kind == PackageKind::WindowsZip) {
        m_message = QStringLiteral(
                        "压缩包已校验完成，并已打开所在位置：%1\n"
                        "请先手动保存并退出麒麟清单，再解压覆盖程序目录；本程序不会自动退出或替换文件。")
                        .arg(m_packagePath);
    } else {
        m_message = QStringLiteral(
                        "当前安装位置不支持自动切换，已改为手动安装：%1\n"
                        "SHA-256：%2\n请核对哈希后使用对应安装方式手动安装，本程序未退出。")
                        .arg(m_packagePath, m_artifact.sha256);
    }
    emit stateChanged();
    emit manualInstallReady(m_message);
}

void InstallCoordinator::abortForShutdown()
{
    m_timeoutTimer.stop();
    m_settleTimer.stop();
    m_commitTimer.stop();
    m_browserTimer.stop();
    if (m_uiFrozen && m_hooks.unfreezeUi) m_hooks.unfreezeUi();
    m_uiFrozen = false;
    m_frozen = false;
    m_settling = false;
    m_phase = Phase::Idle;
    m_message.clear();
    m_participants.clear();
    m_acked.clear();
}

} // namespace updates
} // namespace kl
