#include "UpdateService.h"

#include <QDir>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include "../../Common.h"

namespace kl {
namespace updates {
namespace {

QString networkErrorText(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("找不到更新服务器主机");
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("更新服务器拒绝了连接");
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("更新服务器关闭了连接");
    case QNetworkReply::TimeoutError:
    case QNetworkReply::OperationCanceledError:
        return QStringLiteral("连接更新服务器超时");
    case QNetworkReply::AuthenticationRequiredError:
        return QStringLiteral("更新服务器要求认证");
    default:
        return QStringLiteral("网络错误（%1）").arg(static_cast<int>(error));
    }
}

} // namespace

PendingOutcome evaluatePendingInstall(const QString &appVersion, const QString &pendingVersion)
{
    if (pendingVersion.trimmed().isEmpty()) return PendingOutcome::None;
    VersionTriple app, pending;
    if (!parseStrictVersion(appVersion, &app) || !parseStrictVersion(pendingVersion, &pending))
        return PendingOutcome::None;
    const int order = compareVersions(app, pending);
    if (order == 0) return PendingOutcome::Completed;
    return order > 0 ? PendingOutcome::Superseded : PendingOutcome::StillPending;
}

bool updatePromptPostponed(const QDateTime &postponeUntil, const QDateTime &now)
{
    return postponeUntil.isValid() && now.isValid() && now < postponeUntil;
}

UpdateService::UpdateService(InstallIdentity identity, QObject *parent)
    : QObject(parent), m_identity(identity), m_nam(new QNetworkAccessManager(this))
{
    if (!m_identity.isValid())
        m_identityError = QStringLiteral("当前安装缺少有效的 install-info.json 安装身份");
    m_autoTimer.setInterval(m_autoCheckIntervalMs);
    m_stallTimer.setSingleShot(true);
    connect(&m_autoTimer, &QTimer::timeout, this, [this]() {
        if (m_state == State::Checking || m_state == State::Downloading || m_state == State::Ready)
            return;
        runCheck(true);
    });
    connect(&m_stallTimer, &QTimer::timeout, this, [this]() {
        if (m_downloadReply && m_downloadReply->isRunning())
            abortDownload(QStringLiteral("下载长时间没有进展，已停止"));
    });
}

UpdateService::~UpdateService()
{
    if (m_checkReply) m_checkReply->abort();
    if (m_downloadReply) m_downloadReply->abort();
    if (m_downloadFile.isOpen()) m_downloadFile.close();
}

void UpdateService::setState(State state, const QString &error)
{
    m_state = state;
    m_error = error;
    emit stateChanged();
}

void UpdateService::setBaseUrl(const QString &baseUrl)
{
    const QString trimmed = baseUrl.trimmed();
    stopAutomaticChecks();
    if (trimmed.isEmpty()) {
        m_baseUrl.clear();
        m_base = QUrl();
        setState(State::Disabled);
        return;
    }
    QUrl url(trimmed, QUrl::TolerantMode);
    if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty())
        url = QUrl(QStringLiteral("http://") + trimmed, QUrl::TolerantMode);
    if (!url.isValid() || (url.scheme() != QStringLiteral("http")
                           && url.scheme() != QStringLiteral("https"))
        || url.host().isEmpty()) {
        m_baseUrl.clear();
        m_base = QUrl();
        setState(State::Disabled, QStringLiteral("更新服务器地址无效，应形如 http://主机:端口"));
        return;
    }
    QString path = url.path();
    if (path.isEmpty()) path = QStringLiteral("/");
    if (!path.endsWith(QLatin1Char('/'))) path += QLatin1Char('/');
    url.setPath(path);
    m_baseUrl = url.toString();
    m_base = url;
    setState(State::Idle);
}

void UpdateService::setAutomaticCheckTiming(int firstDelayMs, int intervalMs)
{
    m_firstCheckDelayMs = firstDelayMs;
    m_autoCheckIntervalMs = intervalMs;
    m_autoTimer.setInterval(m_autoCheckIntervalMs);
}

void UpdateService::startAutomaticChecks()
{
    if (m_baseUrl.isEmpty() || !m_identity.isValid()) return;
    if (!m_autoTimer.isActive()) m_autoTimer.start();
    if (m_firstCheckPending) return;
    m_firstCheckPending = true;
    QTimer::singleShot(m_firstCheckDelayMs, this, [this]() {
        m_firstCheckPending = false;
        // 停止自动检查（用户关闭开关/改地址）后，已排程的首查一并作废。
        if (!m_autoTimer.isActive()) return;
        if (m_baseUrl.isEmpty() || !m_identity.isValid()) return;
        if (m_state == State::Checking || m_state == State::Downloading
            || m_state == State::Ready)
            return;
        runCheck(true);
    });
}

void UpdateService::stopAutomaticChecks()
{
    m_autoTimer.stop();
}

const UpdateArtifact *UpdateService::targetArtifact() const
{
    // user-bundle 身份只匹配清单顶层 userBundles，其余身份只匹配 artifacts。
    return m_manifest.findArtifact(m_identity.platform, m_identity.arch, m_identity.variant);
}

QString UpdateService::cacheDirPath() const
{
    return dataDirPath() + QStringLiteral("/updates/cache");
}

QString UpdateService::cacheFilePath(const UpdateArtifact &artifact) const
{
    QString suffix;
    if (artifact.path.endsWith(QStringLiteral(".tar.gz")))
        suffix = QStringLiteral(".tar.gz");
    else {
        const int dot = artifact.path.lastIndexOf(QLatin1Char('.'));
        if (dot >= 0) suffix = artifact.path.mid(dot);
    }
    return cacheDirPath() + QStringLiteral("/kylinmemo_%1_%2_%3%4")
        .arg(m_manifest.version, m_identity.arch, m_identity.variant, suffix);
}

void UpdateService::checkNow()
{
    runCheck(false);
}

// automatic 区分来源：手动检查无法执行时同步回报原因并保持状态可见，
// 自动检查在同样情况下静默跳过（不打扰用户，也不伪造一次“已检查”）。
// 已有检查在途时不重复发请求，结果按其真实来源发出，来源不会被覆盖。
void UpdateService::runCheck(bool automatic)
{
    if (m_state == State::Downloading) {
        if (!automatic)
            emit checkFinished(false, QStringLiteral("正在下载更新，请稍后再检查"), false);
        return;
    }
    if (m_baseUrl.isEmpty()) {
        if (!automatic)
            emit checkFinished(false, QStringLiteral("未配置更新服务器地址"), false);
        return;
    }
    if (!m_identity.isValid()) {
        if (!automatic) {
            setState(State::Failed, QStringLiteral("无法确定安装身份：%1").arg(m_identityError));
            emit checkFinished(false, m_error, false);
        }
        return;
    }
    if (m_checkReply) return;
    m_checkAutomatic = automatic;
    m_verifiedFilePath.clear();
    setState(State::Checking);
    const QUrl manifestRequestUrl = m_base.resolved(QUrl(QStringLiteral("updates/v2/stable/manifest.json")));
    m_lastManifestUrl = manifestRequestUrl;
    QNetworkRequest request(manifestRequestUrl);
    // 禁止 QNAM 自动跟随 3xx：跨源跳转或 https 降级到 http 一律拒绝。
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
#else
    // Before Qt 5.9 QNAM does not follow redirects unless the caller does so
    // explicitly; the 3xx status is still checked below and rejected.
#endif
    request.setRawHeader("User-Agent", "KylinMemo-Update");
    QNetworkReply *reply = m_nam->get(request);
    m_checkReply = reply;
    const QPointer<QNetworkReply> guard(reply);
    QTimer::singleShot(m_requestTimeoutMs, this, [this, guard]() {
        if (guard.data() && guard.data() == m_checkReply.data() && guard->isRunning()) {
            guard->setProperty("abortReason", QStringLiteral("检查更新超时"));
            guard->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, automatic]() {
        reply->deleteLater();
        if (m_checkReply.data() != reply) return;
        m_checkReply.clear();
        const QString reason = reply->property("abortReason").toString();
        if (reply->error() != QNetworkReply::NoError) {
            // QNAM 对 4xx/5xx 也会设置 error()，此时优先用状态码描述。
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            QString message;
            if (status >= 400)
                message = QStringLiteral("服务器没有返回更新清单（HTTP %1）").arg(status);
            else
                message = reason.isEmpty() ? networkErrorText(reply->error()) : reason;
            setState(State::Failed, message);
            emit checkFinished(false, message, automatic);
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 300 && status < 400) {
            const QString message = QStringLiteral("更新服务器返回重定向（HTTP %1），已拒绝跟随").arg(status);
            setState(State::Failed, message);
            emit checkFinished(false, message, automatic);
            return;
        }
        const QByteArray body = reply->readAll();
        if (status != 200) {
            const QString message = QStringLiteral("服务器没有返回更新清单（HTTP %1）").arg(status);
            setState(State::Failed, message);
            emit checkFinished(false, message, automatic);
            return;
        }
        if (body.size() > ManifestMaxBytes) {
            const QString message = QStringLiteral("更新清单过大，已拒绝处理");
            setState(State::Failed, message);
            emit checkFinished(false, message, automatic);
            return;
        }
        finishCheck(body, automatic);
    });
}

void UpdateService::finishCheck(const QByteArray &body, bool automatic)
{
    QString error;
    const UpdateManifest manifest = parseManifest(body, &error);
    if (!error.isEmpty() || manifest.artifacts.isEmpty()) {
        const QString message = error.isEmpty()
            ? QStringLiteral("更新清单没有任何安装包") : error;
        setState(State::Failed, message);
        emit checkFinished(false, message, automatic);
        return;
    }
    m_manifest = manifest;
    const UpdateArtifact *artifact = targetArtifact();
    if (!artifact) {
        const QString message = QStringLiteral("服务器没有提供与当前安装匹配的更新包（%1）")
                                     .arg(m_identity.targetKey());
        setState(State::Failed, message);
        emit checkFinished(false, message, automatic);
        return;
    }
    VersionTriple current, remote;
    parseStrictVersion(m_identity.version, &current);
    parseStrictVersion(m_manifest.version, &remote);
    if (compareVersions(remote, current) > 0) {
        setState(State::UpdateAvailable);
        const QString message = QStringLiteral("发现新版本 %1（当前 %2）")
                                    .arg(m_manifest.version, m_identity.version);
        emit checkFinished(true, message, automatic);
    } else {
        setState(State::UpToDate);
        emit checkFinished(false, QStringLiteral("已是最新版本 %1").arg(m_identity.version),
                           automatic);
    }
}

void UpdateService::download()
{
    if (m_state != State::UpdateAvailable || m_downloadReply) return;
    const UpdateArtifact *artifact = targetArtifact();
    if (!artifact) return;
    QDir().mkpath(cacheDirPath());
    const QString finalPath = cacheFilePath(*artifact);
    const QString partPath = finalPath + QStringLiteral(".part");
    if (QFile::exists(finalPath)) QFile::remove(finalPath);
    QFile::remove(partPath);
    m_downloadFile.setFileName(partPath);
    if (!m_downloadFile.open(QIODevice::WriteOnly)) {
        m_error = QStringLiteral("无法写入更新缓存：%1").arg(partPath);
        emit downloadFailed(m_error);
        return;
    }
    m_hash.reset();
    m_downloadedBytes = 0;
    setState(State::Downloading);
    QUrl url = m_base.resolved(QUrl(QStringLiteral("updates/") + artifact->path));
    // 防御：解析后的路径必须仍在自己的 updates/ 前缀下。
    QString basePrefix = m_base.path();
    if (!basePrefix.endsWith(QLatin1Char('/'))) basePrefix += QLatin1Char('/');
    if (!url.path().startsWith(basePrefix + QStringLiteral("updates/"))
        || !(url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https"))) {
        m_downloadFile.close();
        QFile::remove(partPath);
        setState(State::UpdateAvailable, QStringLiteral("更新包地址不合法，已拒绝下载"));
        emit downloadFailed(m_error);
        return;
    }
    QNetworkRequest request(url);
    m_downloadUrl = url;
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
#endif
    request.setRawHeader("User-Agent", "KylinMemo-Update");
    QNetworkReply *reply = m_nam->get(request);
    m_downloadReply = reply;
    startStallWatchdog();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, artifact]() {
        if (m_downloadReply.data() != reply) return;
        const QByteArray chunk = reply->readAll();
        if (m_downloadFile.write(chunk) != chunk.size()) {
            abortDownload(QStringLiteral("写入更新缓存失败"));
            return;
        }
        m_hash.addData(chunk);
        m_downloadedBytes += chunk.size();
        startStallWatchdog();
        emit downloadProgress(m_downloadedBytes, artifact->size);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, artifact, finalPath, partPath]() {
        reply->deleteLater();
        if (m_downloadReply.data() != reply) return;
        m_downloadReply.clear();
        m_stallTimer.stop();
        const QString reason = reply->property("abortReason").toString();
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            QString message;
            if (status >= 400)
                message = QStringLiteral("下载更新失败（HTTP %1）").arg(status);
            else
                message = reason.isEmpty() ? networkErrorText(reply->error()) : reason;
            m_downloadFile.close();
            QFile::remove(partPath);
            setState(State::UpdateAvailable, message);
            emit downloadFailed(message);
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 300 && status < 400) {
            m_downloadFile.close();
            QFile::remove(partPath);
            const QString message = QStringLiteral("下载更新返回重定向（HTTP %1），已拒绝跟随").arg(status);
            setState(State::UpdateAvailable, message);
            emit downloadFailed(message);
            return;
        }
        if (status != 200) {
            m_downloadFile.close();
            QFile::remove(partPath);
            const QString message = QStringLiteral("下载更新失败（HTTP %1）").arg(status);
            setState(State::UpdateAvailable, message);
            emit downloadFailed(message);
            return;
        }
        // 结束前可能有未读数据。
        const QByteArray rest = reply->readAll();
        if (!rest.isEmpty()) {
            m_downloadFile.write(rest);
            m_hash.addData(rest);
            m_downloadedBytes += rest.size();
            emit downloadProgress(m_downloadedBytes, artifact->size);
        }
        m_downloadFile.close();
        QString message;
        if (m_downloadedBytes != artifact->size)
            message = QStringLiteral("安装包大小不符（预期 %1 字节，收到 %2 字节）")
                          .arg(artifact->size).arg(m_downloadedBytes);
        else if (m_hash.result().toHex() != artifact->sha256.toLatin1())
            message = QStringLiteral("安装包校验失败，已丢弃下载内容");
        if (!message.isEmpty()) {
            QFile::remove(partPath);
            setState(State::UpdateAvailable, message);
            emit downloadFailed(message);
            return;
        }
        if (QFile::exists(finalPath)) QFile::remove(finalPath);
        if (!QFile::rename(partPath, finalPath)) {
            QFile::remove(partPath);
            setState(State::UpdateAvailable, QStringLiteral("保存安装包失败"));
            emit downloadFailed(m_error);
            return;
        }
        m_verifiedFilePath = finalPath;
        setState(State::Ready);
        emit downloadSucceeded(finalPath);
    });
}

void UpdateService::cancelDownload()
{
    if (!m_downloadReply) return;
    abortDownload(QStringLiteral("下载已取消"));
}

void UpdateService::startStallWatchdog()
{
    m_stallTimer.start(m_stallTimeoutMs);
}

void UpdateService::abortDownload(const QString &reason)
{
    if (!m_downloadReply) return;
    m_downloadReply->setProperty("abortReason", reason);
    m_downloadReply->abort();
}

} // namespace updates
} // namespace kl
