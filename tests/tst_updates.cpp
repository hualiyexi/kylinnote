#include <QtTest/QtTest>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QMap>
#include <QPointer>
#include <QSettings>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QLockFile>
#include <QProcess>
#ifdef Q_OS_LINUX
#include <QTextCodec>
#endif

#include "Common.h"
#include "app/Settings.h"
#include "app/updates/InstallIdentity.h"
#include "platform/UpdateInstaller.h"
#include "platform/StandaloneUpdater.h"
#include "platform/UpdateJob.h"
#include "app/updates/InstallCoordinator.h"
#include "app/updates/UpdateManifest.h"
#include "app/updates/UpdateService.h"

using namespace kl;

namespace {

// 极简本地 HTTP 夹具：按路径返回预设响应，支持挂起、断连与部分发送。
class FixtureHttpServer : public QObject {
    Q_OBJECT
public:
    struct Response {
        int status = 200;
        QByteArray body;
        int delayMs = 0;
        bool hang = false;              // 收到请求后不回应
        bool abortConnection = false;   // 立即断开
        int partialBytes = -1;          // >=0 时只发送前 N 字节后停住
        QByteArray location;            // 非空时发送 Location 头，验证客户端拒绝跳转
    };

    bool start()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (m_server.hasPendingConnections()) takeRequest(m_server.nextPendingConnection());
        });
        return m_server.listen(QHostAddress::LocalHost, 0);
    }
    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
    }
    quint16 port() const { return m_server.serverPort(); }
    void setRoute(const QString &path, const Response &response) { m_routes.insert(path, response); }
    int hitCount(const QString &path) const { return m_hits.value(path, 0); }

private:
    void takeRequest(QTcpSocket *socket)
    {
        socket->setParent(this);
        auto *buffer = new QByteArray();
        connect(socket, &QObject::destroyed, socket, [buffer]() { delete buffer; });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer]() {
            buffer->append(socket->readAll());
            if (!buffer->contains("\r\n\r\n")) return;
            const QString path = QString::fromLatin1(buffer->split(' ').value(1));
            buffer->clear();
            if (!m_routes.contains(path)) {
                socket->write(QStringLiteral("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n"
                                             "Connection: close\r\n\r\n").toLatin1());
                socket->disconnectFromHost();
                return;
            }
            m_hits[path] = m_hits.value(path, 0) + 1;
            respond(socket, m_routes.value(path));
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    }
    void respond(QTcpSocket *socket, const Response &response)
    {
        if (response.abortConnection) { socket->abort(); return; }
        if (response.hang) return;
        const QByteArray body = response.partialBytes >= 0
            ? response.body.left(response.partialBytes) : response.body;
        QByteArray packet = QStringLiteral("HTTP/1.0 %1 X\r\n").arg(response.status).toLatin1();
        packet += "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n";
        if (!response.location.isEmpty())
            packet += "Location: " + response.location + "\r\n";
        packet += "Connection: close\r\n\r\n";
        packet += body;
        const auto write = [socket, packet, response]() {
            socket->write(packet);
            if (response.partialBytes < 0) socket->disconnectFromHost();
        };
        if (response.delayMs > 0) QTimer::singleShot(response.delayMs, socket, write);
        else write();
    }

    QTcpServer m_server;
    QMap<QString, Response> m_routes;
    QMap<QString, int> m_hits;
};

QString sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

updates::InstallIdentity makeIdentity(const QString &version)
{
    updates::InstallIdentity identity;
    identity.product = QStringLiteral("kylinmemo");
    identity.platform = updates::currentBuildPlatform();
    identity.arch = updates::currentBuildArch();
    identity.variant = identity.platform == QStringLiteral("linux")
        ? QStringLiteral("system-qt") : QStringLiteral("setup");
    identity.version = version;
    return identity;
}

QByteArray installInfoJson(const QString &variant)
{
    return QStringLiteral(
        "{\"product\":\"kylinmemo\",\"platform\":\"%1\",\"version\":\"%2\","
        "\"arch\":\"%3\",\"variant\":\"%4\"}")
        .arg(updates::currentBuildPlatform(), QStringLiteral(KYLINMEMO_VERSION),
             updates::currentBuildArch(), variant)
        .toUtf8();
}

QString artifactSuffix()
{
    return updates::currentBuildPlatform() == QStringLiteral("linux")
        ? QStringLiteral(".deb") : QStringLiteral(".exe");
}

QByteArray buildManifestJson(const QString &version, const QString &relativePath,
                             const QByteArray &artifactBody)
{
    const QString sha = sha256Hex(artifactBody);
    const QString json = QStringLiteral(
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"channel\": \"stable\",\n"
        "  \"version\": \"%1\",\n"
        "  \"publishedAt\": \"2026-11-13T08:00:00Z\",\n"
        "  \"notes\": \"测试版本说明\",\n"
        "  \"artifacts\": [\n"
        "    {\"platform\": \"%2\", \"arch\": \"%3\", \"variant\": \"%4\", "
        "\"packageVersion\": \"%1\",\n"
        "     \"path\": \"%5\", \"size\": %6, \"sha256\": \"%7\"}\n"
        "  ]\n"
        "}")
        .arg(version,
             updates::currentBuildPlatform(),
             updates::currentBuildArch(),
             updates::currentBuildPlatform() == QStringLiteral("linux")
                 ? QStringLiteral("system-qt") : QStringLiteral("setup"),
             relativePath)
        .arg(artifactBody.size())
        .arg(sha);
    return json.toUtf8();
}

QString manifestRoute(const QString &prefix = QString())
{
    return prefix + QStringLiteral("/updates/v2/stable/manifest.json");
}

// 带可选 history 的清单：historyValue 为原样 JSON 值（null QString 表示完全省略该键）。
QByteArray manifestWithHistory(const QString &version, const QString &historyValue,
                               const QByteArray &artifactBody)
{
    const QString sha = sha256Hex(artifactBody);
    const QString relative = QStringLiteral("files/%1/%2-%3-%4/pkg%5")
        .arg(version, updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    QString historyLine;
    if (!historyValue.isNull())
        historyLine = QStringLiteral("  \"history\": %1,\n").arg(historyValue);
    const QString json = QStringLiteral(
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"channel\": \"stable\",\n"
        "  \"version\": \"%1\",\n"
        "  \"publishedAt\": \"2026-11-14T08:00:00Z\",\n"
        "  \"notes\": \"顶部公告\",\n"
        "%2"
        "  \"artifacts\": [\n"
        "    {\"platform\": \"%3\", \"arch\": \"%4\", \"variant\": \"%5\", "
        "\"packageVersion\": \"%1\",\n"
        "     \"path\": \"%6\", \"size\": %7, \"sha256\": \"%8\"}\n"
        "  ]\n"
        "}")
        .arg(version, historyLine,
             updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, relative)
        .arg(artifactBody.size())
        .arg(sha);
    return json.toUtf8();
}

// 等待条件成立或超时。
bool waitFor(int timeoutMs, const std::function<bool()> &condition)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeoutMs) {
        if (condition()) return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qSleep(10);
    }
    return condition();
}

} // namespace

class UpdatesTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init() { m_dir.reset(new QTemporaryDir); QVERIFY(m_dir->isValid());
        qputenv("KYLINMEMO_DATA_DIR", m_dir->path().toUtf8()); }
    void cleanup() { qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", "");
        qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", "");
        qputenv("KYLINMEMO_UPDATE_HELPER_PATH", "");
        qputenv("KYLINMEMO_UPDATE_HANDSHAKE_TIMEOUT_MS", ""); m_dir.reset(); }

    void versionParsing_data();
    void versionParsing();
    void versionCompare();
    void manifestParsing();
    void manifestHistoryParsing();
    void releaseNotesForUpgrade();
    void artifactPathValidation();
    void fullReleaseManifestParses();
    void manifestTargetSelection();
    void identityParsing();
    void identityReadFromOverride();
    void identityUserBundlePrefix();
    void serviceUserBundleSelectsUserBundles();
    void userBundleManifestRules();
    void serviceUserBundleRejectsFallbackAndRedirects();
    void strictPackageVerificationRules();
    void tarListingValidationRules();
    void updateJobContainmentRules();
    void processAliveHelper();
    void coordinatorHappyPathAndJobFiles();
    void coordinatorDirtyPresenceAndLeave();
    void coordinatorQuietWindowCapturesNewTabs();
    void coordinatorTimeoutAndSaveFailure();
    void coordinatorStaleAckAndInputValidation();
    void coordinatorStageFailuresUnfreezeAndClean();
    void coordinatorManualModesAndZip();
    void coordinatorBrowserFallbackOnlyWhenNoPages();
    void realHelperWaitsForLockAndRunsFakeInstaller();
    void realHelperTimesOutWhenOldProcessAlive();
    void realHelperReportsFakeInstallerFailure();
    void realHelperHoldsSingleInstanceLockDuringInstall();
    void pendingEvaluation();
    void postponeDecision();
    void verifyInstallerFileChecks();
    void settingsUpdateDefaults();
    void baseUrlNormalization();
    void serviceCheckFindsUpdate();
    void serviceCheckUpToDate();
    void serviceCheckHttpError();
    void serviceCheckTimeout();
    void serviceCheckMissingTarget();
    void serviceCheckNotConfigured();
    void serviceCheckAutomaticSource();
    void serviceAutomaticSkipsWhenReady();
    void serviceDownloadSucceeds();
    void serviceDownloadHashMismatch();
    void serviceDownloadSizeMismatch();
    void serviceDownloadCancel();
    void serviceDownloadStall();
    void serviceRespectsBasePrefix();
    void installerHandOffFake();

private:
    QScopedPointer<QTemporaryDir> m_settingsDir;
    QScopedPointer<QTemporaryDir> m_dir;
};

void UpdatesTest::initTestCase()
{
    // 把 QSettings(IniFormat, UserScope) 重定向到本测试专属目录：
    // Settings 单例只构造一次，此后的所有读写都不触碰真实用户配置。
    m_settingsDir.reset(new QTemporaryDir);
    QVERIFY2(m_settingsDir->isValid(), "cannot create settings temp dir");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       m_settingsDir->path() + QStringLiteral("/settings"));
}

void UpdatesTest::versionParsing_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("valid");
    QTest::newRow("plain") << QStringLiteral("1.2.0") << true;
    QTest::newRow("zeros") << QStringLiteral("0.0.0") << true;
    QTest::newRow("large") << QStringLiteral("10.20.30") << true;
    QTest::newRow("two-parts") << QStringLiteral("1.2") << false;
    QTest::newRow("four-parts") << QStringLiteral("1.2.3.4") << false;
    QTest::newRow("leading-zero") << QStringLiteral("1.02.0") << false;
    QTest::newRow("prefix-v") << QStringLiteral("v1.2.0") << false;
    QTest::newRow("suffix") << QStringLiteral("1.2.0-rc1") << false;
    QTest::newRow("empty") << QString() << false;
}

void UpdatesTest::versionParsing()
{
    QFETCH(QString, text);
    QFETCH(bool, valid);
    updates::VersionTriple triple;
    QCOMPARE(updates::parseStrictVersion(text, &triple), valid);
    if (!valid) return;
    QCOMPARE(triple.major, text.split(QLatin1Char('.')).at(0).toInt());
    QCOMPARE(triple.minor, text.split(QLatin1Char('.')).at(1).toInt());
    QCOMPARE(triple.patch, text.split(QLatin1Char('.')).at(2).toInt());
}

void UpdatesTest::versionCompare()
{
    updates::VersionTriple a, b;
    QVERIFY(updates::parseStrictVersion(QStringLiteral("1.9.0"), &a));
    QVERIFY(updates::parseStrictVersion(QStringLiteral("1.10.0"), &b));
    QCOMPARE(updates::compareVersions(a, b), -1);
    QVERIFY(updates::parseStrictVersion(QStringLiteral("2.0.0"), &a));
    QVERIFY(updates::parseStrictVersion(QStringLiteral("1.99.99"), &b));
    QCOMPARE(updates::compareVersions(a, b), 1);
    QVERIFY(updates::parseStrictVersion(QStringLiteral("3.4.5"), &a));
    QVERIFY(updates::parseStrictVersion(QStringLiteral("3.4.5"), &b));
    QCOMPARE(updates::compareVersions(a, b), 0);
}

void UpdatesTest::manifestParsing()
{
    const QByteArray body = QByteArrayLiteral("fake-installer-bytes");
    QByteArray good = buildManifestJson(QStringLiteral("1.2.0"),
        QStringLiteral("files/1.2.0/") + updates::currentBuildPlatform() + QStringLiteral("-")
            + updates::currentBuildArch() + QStringLiteral("-var/pkg") + artifactSuffix(),
        body);
    QString error;
    updates::UpdateManifest manifest = updates::parseManifest(good, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(manifest.version, QStringLiteral("1.2.0"));
    QCOMPARE(manifest.artifacts.size(), 1);

    auto expectFail = [&body](const QByteArray &json, const char *what) {
        QString error;
        updates::UpdateManifest manifest = updates::parseManifest(json, &error);
        QVERIFY2(!error.isEmpty(), what);
        QVERIFY2(manifest.artifacts.isEmpty(), what);
    };
    expectFail(QByteArrayLiteral("{}"), "empty object");
    expectFail(QByteArrayLiteral("not json"), "invalid json");
    expectFail("[]", "not an object");
    // schemaVersion 错误
    expectFail(good.replace("\"schemaVersion\": 1", "\"schemaVersion\": 2"), "schema");
    // channel 错误
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2.0"), QStringLiteral("files/1.2.0/a/b/c.deb"), body);
        expectFail(json.replace("\"channel\": \"stable\"", "\"channel\": \"beta\""), "channel");
    }
    // 版本不合法
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2"), QStringLiteral("files/1.2/a/b/c.deb"), body);
        expectFail(json, "bad version");
    }
    // packageVersion 不一致
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2.0"), QStringLiteral("files/1.2.0/a/b/c.deb"), body);
        expectFail(json.replace("\"packageVersion\": \"1.2.0\"", "\"packageVersion\": \"1.2.1\""),
                   "packageVersion");
    }
    // 路径越界
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2.0"), QStringLiteral("files/1.2.0/a/b/../../../c.deb"), body);
        expectFail(json, "path escape");
    }
    // 路径绝对
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2.0"), QStringLiteral("/etc/passwd"), body);
        expectFail(json, "absolute path");
    }
    // 路径版本前缀不符
    {
        QByteArray json = buildManifestJson(QStringLiteral("1.2.0"), QStringLiteral("files/1.1.0/a/b/c.deb"), body);
        expectFail(json, "wrong version prefix");
    }
    // 重复目标
    {
        const QString zero = QString(64, QLatin1Char('0'));
        const QByteArray json = QStringLiteral(
            "{\"schemaVersion\":1,\"channel\":\"stable\",\"version\":\"1.2.0\","
            "\"publishedAt\":\"t\",\"notes\":\"\",\"artifacts\":["
            "{\"platform\":\"linux\",\"arch\":\"arm64\",\"variant\":\"system-qt\","
            "\"packageVersion\":\"1.2.0\",\"path\":\"files/1.2.0/linux-arm64-system-qt/a.deb\","
            "\"size\":1,\"sha256\":\"%1\"},"
            "{\"platform\":\"linux\",\"arch\":\"arm64\",\"variant\":\"system-qt\","
            "\"packageVersion\":\"1.2.0\",\"path\":\"files/1.2.0/linux-arm64-system-qt/b.deb\","
            "\"size\":1,\"sha256\":\"%1\"}]}")
            .arg(zero)
            .toUtf8();
        expectFail(json, "duplicate target");
    }
}

void UpdatesTest::manifestHistoryParsing()
{
    const QByteArray body = QByteArrayLiteral("history-pkg");
    // 乱序书写也会按版本升序规范化。
    const QString entries = QStringLiteral(
        "[{\"version\":\"1.4.0\",\"publishedAt\":\"2026-11-05T08:00:00Z\",\"notes\":\"1.4 公告\"},"
        "{\"version\":\"1.2.0\",\"publishedAt\":\"2026-10-01T08:00:00Z\",\"notes\":\"1.2 公告\"},"
        "{\"version\":\"1.3.0\",\"publishedAt\":\"2026-10-20T08:00:00Z\",\"notes\":\"1.3 公告\"}]");
    QString error;
    updates::UpdateManifest manifest = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.4.0"), entries, body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(manifest.history.size(), 3);
    QCOMPARE(manifest.history.at(0).version, QStringLiteral("1.2.0"));
    QCOMPARE(manifest.history.at(1).version, QStringLiteral("1.3.0"));
    QCOMPARE(manifest.history.at(2).version, QStringLiteral("1.4.0"));
    QCOMPARE(manifest.history.at(1).notes, QStringLiteral("1.3 公告"));
    QCOMPARE(manifest.history.at(1).publishedAt, QStringLiteral("2026-10-20T08:00:00Z"));
    // notes 允许为空字符串（但键必须存在且是字符串）。
    const QString emptyNotes = QStringLiteral(
        "[{\"version\":\"1.4.0\",\"publishedAt\":\"2026-11-05T08:00:00Z\",\"notes\":\"\"}]");
    error.clear();
    manifest = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.4.0"), emptyNotes, body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(manifest.history.size(), 1);
    QVERIFY(manifest.history.at(0).notes.isEmpty());
    // 空 history 数组等价于旧清单：无逐版本公告。
    error.clear();
    manifest = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.4.0"), QStringLiteral("[]"), body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(manifest.history.isEmpty());

    auto expectFail = [body](const QString &historyValue, const char *what) {
        QString error;
        updates::UpdateManifest manifest = updates::parseManifest(
            manifestWithHistory(QStringLiteral("1.4.0"), historyValue, body), &error);
        QVERIFY2(!error.isEmpty(), what);
        QVERIFY2(manifest.artifacts.isEmpty(), what);
    };
    // history 不是数组
    expectFail(QStringLiteral("\"text\""), "history not array");
    expectFail(QStringLiteral("3"), "history number");
    // 项不是对象
    expectFail(QStringLiteral("[\"1.2.0\"]"), "item not object");
    // 版本不合法 / 缺失
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2\",\"publishedAt\":\"t\",\"notes\":\"n\"}]"), "bad item version");
    expectFail(QStringLiteral(
        "[{\"publishedAt\":\"t\",\"notes\":\"n\"}]"), "missing item version");
    // publishedAt 为空 / 缺失
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"\",\"notes\":\"n\"}]"), "empty publishedAt");
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2.0\",\"notes\":\"n\"}]"), "missing publishedAt");
    // notes 缺失或不是字符串
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"t\"}]"), "missing notes");
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"t\",\"notes\":3}]"), "notes not string");
    // 重复版本（与书写顺序无关）
    expectFail(QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"t\",\"notes\":\"a\"},"
        "{\"version\":\"1.2.0\",\"publishedAt\":\"t2\",\"notes\":\"b\"}]"), "duplicate version");
}

void UpdatesTest::releaseNotesForUpgrade()
{
    const QByteArray body = QByteArrayLiteral("notes-pkg");
    const QString entries = QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"2026-10-01T08:00:00Z\",\"notes\":\"1.2 公告\"},"
        "{\"version\":\"1.3.0\",\"publishedAt\":\"2026-10-20T08:00:00Z\",\"notes\":\"1.3 公告\"},"
        "{\"version\":\"1.4.0\",\"publishedAt\":\"2026-11-05T08:00:00Z\",\"notes\":\"1.4 公告\"}]");
    QString error;
    const updates::UpdateManifest manifest = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.4.0"), entries, body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));

    using updates::ReleaseNote;
    auto versionsOf = [](const QVector<ReleaseNote> &notes) {
        QStringList versions;
        for (const ReleaseNote &note : notes) versions << note.version;
        return versions;
    };
    // 当前 < 版本 <= 目标：升序返回。
    QCOMPARE(versionsOf(updates::releaseNotesForUpgrade(
                  manifest, QStringLiteral("1.1.0"))),
             QStringList({QStringLiteral("1.2.0"), QStringLiteral("1.3.0"), QStringLiteral("1.4.0")}));
    QCOMPARE(versionsOf(updates::releaseNotesForUpgrade(
                  manifest, QStringLiteral("1.2.0"))),
             QStringList({QStringLiteral("1.3.0"), QStringLiteral("1.4.0")}));
    // 当前已是目标版本：无公告。
    QVERIFY(updates::releaseNotesForUpgrade(manifest, QStringLiteral("1.4.0")).isEmpty());
    QVERIFY(updates::releaseNotesForUpgrade(manifest, QStringLiteral("2.0.0")).isEmpty());
    // 高于目标的 history 条目不纳入。
    const QString withFuture = QStringLiteral(
        "[{\"version\":\"1.2.0\",\"publishedAt\":\"2026-10-01T08:00:00Z\",\"notes\":\"1.2 公告\"},"
        "{\"version\":\"1.9.0\",\"publishedAt\":\"2026-12-01T08:00:00Z\",\"notes\":\"未来版本\"}]");
    error.clear();
    const updates::UpdateManifest capped = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.3.0"), withFuture, body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(versionsOf(updates::releaseNotesForUpgrade(
                  capped, QStringLiteral("1.1.0"))),
             QStringList({QStringLiteral("1.2.0")}));

    // 旧清单（无 history）：目标比当前新时回退为清单自身公告。
    error.clear();
    const updates::UpdateManifest legacy = updates::parseManifest(
        manifestWithHistory(QStringLiteral("1.4.0"), QString(), body), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    const QVector<ReleaseNote> fallback =
        updates::releaseNotesForUpgrade(legacy, QStringLiteral("1.3.0"));
    QCOMPARE(fallback.size(), 1);
    QCOMPARE(fallback.at(0).version, QStringLiteral("1.4.0"));
    QCOMPARE(fallback.at(0).publishedAt, QStringLiteral("2026-11-14T08:00:00Z"));
    QCOMPARE(fallback.at(0).notes, QStringLiteral("顶部公告"));
    // 旧清单且当前不低于目标：空。
    QVERIFY(updates::releaseNotesForUpgrade(legacy, QStringLiteral("1.4.0")).isEmpty());
    QVERIFY(updates::releaseNotesForUpgrade(legacy, QStringLiteral("2.0.0")).isEmpty());
    // 当前版本无法比较时按“未知当前”处理：旧清单回退为清单自身。
    QCOMPARE(updates::releaseNotesForUpgrade(legacy, QStringLiteral("abc")).size(), 1);
    QVERIFY(updates::releaseNotesForUpgrade(manifest, QStringLiteral("abc")).isEmpty());
}

void UpdatesTest::artifactPathValidation()
{
    QVERIFY(updates::isValidArtifactPath(QStringLiteral("files/1.2.0/linux-arm64-system-qt/a.deb"),
                                         QStringLiteral("1.2.0")));
    QVERIFY(!updates::isValidArtifactPath(QStringLiteral("files/1.2.0/a.deb"), QStringLiteral("1.2.0")));
    QVERIFY(!updates::isValidArtifactPath(QStringLiteral("files/1.2.0/"), QStringLiteral("1.2.0")));
    QVERIFY(!updates::isValidArtifactPath(QStringLiteral("/files/1.2.0/a/b"), QStringLiteral("1.2.0")));
    QVERIFY(!updates::isValidArtifactPath(QStringLiteral("files/1.2.0/a/../b/c"), QStringLiteral("1.2.0")));
    QVERIFY(!updates::isValidArtifactPath(QStringLiteral("files/1.3.0/a/b/c"), QStringLiteral("1.2.0")));
}

// 与 packaging/generate-update-manifest.py 的完整 CI release 输出保持同一形状：
// 生成器与客户端之间的协议契约在这里锁定，任一侧改动都会让本用例失败。
void UpdatesTest::fullReleaseManifestParses()
{
    const QByteArray json = QByteArrayLiteral(
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"channel\": \"stable\",\n"
        "  \"version\": \"1.2.0\",\n"
        "  \"publishedAt\": \"2026-11-13T16:51:33Z\",\n"
        "  \"notes\": \"KylinMemo 1.2.0。\",\n"
        "  \"artifacts\": [\n"
        "    {\"platform\": \"linux\", \"arch\": \"arm64\", \"variant\": \"system-qt\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb\", \"size\": 555660,"
        " \"sha256\": \"c6dec06e712acf6ffae779e11445a8416c5d7e0b82f7c84e83ae9c3c1da2c1a3\"},\n"
        "    {\"platform\": \"linux\", \"arch\": \"amd64\", \"variant\": \"system-qt\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/linux-amd64-system-qt/kylinmemo_1.2.0_amd64.deb\", \"size\": 627968,"
        " \"sha256\": \"5ac55e0194d98014bfc4041d64588697b8767c65951432bfa6cd79a66bb53610\"},\n"
        "    {\"platform\": \"windows\", \"arch\": \"amd64\", \"variant\": \"setup\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/windows-amd64-setup/KylinMemo-1.2.0-Windows-x64-Setup.exe\", \"size\": 13423401,"
        " \"sha256\": \"709e46d72391670740d281068c9ee8606dbf1db78ef62e285b36253b21834a2b\"},\n"
        "    {\"platform\": \"windows\", \"arch\": \"amd64\", \"variant\": \"portable\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/windows-amd64-portable/KylinMemo-1.2.0-Windows-x64.zip\", \"size\": 16747842,"
        " \"sha256\": \"8608e8c6c0dc05d25b37941a76ea41a9b31577c35562c91d43718036312052b0\"}\n"
        "  ],\n"
        "  \"userBundles\": [\n"
        "    {\"platform\": \"linux\", \"arch\": \"arm64\", \"variant\": \"user-bundle\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/linux-arm64-user-bundle/kylinmemo_1.2.0_arm64_user-bundle.tar.gz\", \"size\": 524288,"
        " \"sha256\": \"1111111111111111111111111111111111111111111111111111111111111111\"},\n"
        "    {\"platform\": \"linux\", \"arch\": \"amd64\", \"variant\": \"user-bundle\", \"packageVersion\": \"1.2.0\","
        " \"path\": \"files/1.2.0/linux-amd64-user-bundle/kylinmemo_1.2.0_amd64_user-bundle.tar.gz\", \"size\": 524289,"
        " \"sha256\": \"2222222222222222222222222222222222222222222222222222222222222222\"}\n"
        "  ]\n"
        "}");
    QString error;
    const updates::UpdateManifest manifest = updates::parseManifest(json, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(manifest.artifacts.size(), 4);
    QCOMPARE(manifest.userBundles.size(), 2);
    // 每种安装形式各自独立命中，不会串包。
    const QVector<QPair<QString, QString>> targets = {
        {QStringLiteral("system-qt"), QStringLiteral("kylinmemo_1.2.0_arm64.deb")},
        {QStringLiteral("setup"), QStringLiteral("KylinMemo-1.2.0-Windows-x64-Setup.exe")},
        {QStringLiteral("user-bundle"), QStringLiteral("kylinmemo_1.2.0_arm64_user-bundle.tar.gz")},
    };
    for (const auto &target : targets) {
        const updates::UpdateArtifact *artifact =
            manifest.findArtifact(target.first == QStringLiteral("setup")
                                      ? QStringLiteral("windows") : QStringLiteral("linux"),
                                  target.first == QStringLiteral("setup")
                                      ? QStringLiteral("amd64") : QStringLiteral("arm64"),
                                  target.first);
        QVERIFY(artifact);
        QVERIFY(artifact->path.endsWith(target.second));
    }
    QVERIFY(!manifest.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                   QStringLiteral("bundled-qt")));
    // 已退休的 bundled-qt 混入 artifacts，或 v1 清单把 user-bundle 混入 artifacts，都必须整体拒绝。
    QByteArray unsupported = json;
    unsupported.replace("\"variant\": \"system-qt\"", "\"variant\": \"bundled-qt\"");
    QVERIFY(updates::parseManifest(unsupported, &error).artifacts.isEmpty());
    QVERIFY(!error.isEmpty());
    unsupported = json;
    unsupported.replace("\"variant\": \"system-qt\"", "\"variant\": \"user-bundle\"");
    QVERIFY(updates::parseManifest(unsupported, &error).artifacts.isEmpty());
    QVERIFY(!error.isEmpty());
}

void UpdatesTest::manifestTargetSelection()
{
    updates::UpdateManifest manifest;
    updates::UpdateArtifact a;
    a.platform = QStringLiteral("linux"); a.arch = QStringLiteral("arm64");
    a.variant = QStringLiteral("system-qt"); a.size = 1;
    manifest.artifacts.append(a);
    QVERIFY(manifest.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                  QStringLiteral("system-qt")) != nullptr);
    QVERIFY(manifest.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                  QStringLiteral("bundled-qt")) == nullptr);
    QVERIFY(manifest.findArtifact(QStringLiteral("windows"), QStringLiteral("amd64"),
                                  QStringLiteral("setup")) == nullptr);
}

void UpdatesTest::identityParsing()
{
    const QString buildVersion = QStringLiteral(KYLINMEMO_VERSION);
    auto jsonFor = [](const QString &product, const QString &platform, const QString &version,
                      const QString &arch, const QString &variant) {
        return QStringLiteral("{\"product\":\"%1\",\"platform\":\"%2\",\"version\":\"%3\","
                              "\"arch\":\"%4\",\"variant\":\"%5\"}")
            .arg(product, platform, version, arch, variant)
            .toUtf8();
    };
    const QString arch = updates::currentBuildArch();
    const QString variant = updates::currentBuildPlatform() == QStringLiteral("linux")
        ? QStringLiteral("system-qt") : QStringLiteral("setup");
    QString error;
    updates::InstallIdentity identity = updates::parseInstallInfoJson(
        jsonFor(QStringLiteral("kylinmemo"), updates::currentBuildPlatform(), buildVersion,
                arch, variant), &error);
    QVERIFY2(identity.isValid(), qPrintable(error));
    QVERIFY(!updates::parseInstallInfoJson(
        jsonFor(QStringLiteral("other"), updates::currentBuildPlatform(), buildVersion,
                arch, variant), &error).isValid());
    QVERIFY(!updates::parseInstallInfoJson(
        jsonFor(QStringLiteral("kylinmemo"), updates::currentBuildPlatform(),
                QStringLiteral("9.9.9"), arch, variant), &error).isValid());
    QVERIFY(!updates::parseInstallInfoJson(
        jsonFor(QStringLiteral("kylinmemo"), updates::currentBuildPlatform(), buildVersion,
                arch == QStringLiteral("arm64") ? QStringLiteral("amd64")
                                                : QStringLiteral("arm64"),
                variant), &error).isValid());
    QVERIFY(!updates::parseInstallInfoJson(
        jsonFor(QStringLiteral("kylinmemo"), updates::currentBuildPlatform(), buildVersion,
                arch, QStringLiteral("bundle")), &error).isValid());
    QVERIFY(!updates::parseInstallInfoJson(QByteArrayLiteral("{"), &error).isValid());
    const bool linuxBuild = updates::currentBuildPlatform() == QStringLiteral("linux");
    if (linuxBuild) {
        QVERIFY(!updates::parseInstallInfoJson(
            installInfoJson(QStringLiteral("bundled-qt")), &error).isValid());
    } else {
        QVERIFY(updates::parseInstallInfoJson(
            installInfoJson(QStringLiteral("portable")), &error).isValid());
    }
    const QString userVariant = QStringLiteral("user-bundle");
    QCOMPARE(updates::parseInstallInfoJson(installInfoJson(userVariant), &error).isValid(), linuxBuild);
    QCOMPARE(updates::currentBuildVariantChoices().contains(userVariant), linuxBuild);
}

void UpdatesTest::identityReadFromOverride()
{
    qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH",
            (m_dir->path() + QStringLiteral("/missing.json")).toUtf8());
    QString error;
    QVERIFY(!updates::readInstallIdentity(&error).isValid());
    QVERIFY(!error.isEmpty());

    const QString variant = updates::currentBuildPlatform() == QStringLiteral("linux")
        ? QStringLiteral("system-qt") : QStringLiteral("setup");
    const QByteArray json = installInfoJson(variant);
    const QString path = m_dir->path() + QStringLiteral("/install-info.json");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(json);
    file.close();
    qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", path.toUtf8());
    QVERIFY2(updates::readInstallIdentity(&error).isValid(), qPrintable(error));
}

void UpdatesTest::identityUserBundlePrefix()
{
#ifdef Q_OS_LINUX
    const QString prefix = m_dir->path() + QStringLiteral("/versions/1");
    const QString current = m_dir->path() + QStringLiteral("/current");
    const QString lib = prefix + QStringLiteral("/lib/kylinmemo");
    const QString share = prefix + QStringLiteral("/share/kylinmemo");
    const QString info = share + QStringLiteral("/install-info.json");
    QVERIFY(QDir().mkpath(lib));
    QVERIFY(QDir().mkpath(share));
    QVERIFY(QFile::link(prefix, current));
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QVERIFY(write(lib + QStringLiteral("/kylinmemo"), QByteArrayLiteral("stub")));
    QString error;
    const auto read = [&]() {
        return updates::readInstallIdentityForExecutable(
            current + QStringLiteral("/lib/kylinmemo/kylinmemo"), &error);
    };

    // 即使测试覆盖路径有同版本有效 deb 身份（但安装形式不同），也不能跨安装回退。
    const QString decoy = lib + QStringLiteral("/install-info.json");
    QVERIFY(write(decoy, installInfoJson(QStringLiteral("system-qt"))));
    qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", decoy.toUtf8());
    QVERIFY(!read().isValid());
    QVERIFY(!error.isEmpty());
    QVERIFY(write(info, QByteArrayLiteral("{")));
    QVERIFY(!read().isValid());
    QVERIFY(write(info, installInfoJson(QStringLiteral("system-qt"))));
    QVERIFY(!read().isValid());
    QVERIFY(write(info, installInfoJson(QStringLiteral("bundled-qt"))));
    QVERIFY(!read().isValid());

    qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", "");
    const QByteArray user = installInfoJson(QStringLiteral("user-bundle"));
    QVERIFY(write(info, user));
    const auto identity = read();
    QVERIFY2(identity.isValid(), qPrintable(error));
    QVERIFY(identity.isUserBundle());
    QVERIFY(error.isEmpty());
    // 允许 current 指向实际版本，但身份文件本身不能指向别的版本目录。
    const QString other = m_dir->path() + QStringLiteral("/other.json");
    QVERIFY(write(other, user));
    QVERIFY(QFile::remove(info));
    QVERIFY(QFile::link(other, info));
    QVERIFY(!read().isValid());
#else
    QSKIP("仅 Linux 安装使用版本前缀和符号链接");
#endif
}

void UpdatesTest::serviceUserBundleSelectsUserBundles()
{
    // 用户级身份在 Linux 上有效；本测试用 127.0.0.1 本地夹具与内存身份在所有平台验证协议选择。
    updates::InstallIdentity identity;
    identity.product = QStringLiteral("kylinmemo");
    identity.platform = QStringLiteral("linux");
    identity.version = QStringLiteral("1.0.0");
    identity.arch = updates::currentBuildArch();
    identity.variant = QStringLiteral("user-bundle");
    QVERIFY(identity.isValid());

    const QByteArray userPkg = QByteArray("\x1f\x8b", 2) + QByteArray("user-bundle-tar-bytes", 22);
    const QByteArray debPkg = QByteArray("!<arch>\n", 8) + QByteArray("system-deb-bytes", 16);
    const QString arch = identity.arch;
    const QString otherArch = arch == QStringLiteral("arm64") ? QStringLiteral("amd64")
                                                             : QStringLiteral("arm64");
    const QString ubPath = QStringLiteral("files/2.0.0/linux-%1-user-bundle/kylinmemo_2.0.0_%1_user-bundle.tar.gz").arg(arch);
    const QString ubOtherPath = QStringLiteral("files/2.0.0/linux-%1-user-bundle/kylinmemo_2.0.0_%1_user-bundle.tar.gz").arg(otherArch);
    const QString debPath = QStringLiteral("files/2.0.0/linux-%1-system-qt/kylinmemo_2.0.0_%1.deb").arg(arch);

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("channel"), QStringLiteral("stable"));
    root.insert(QStringLiteral("version"), QStringLiteral("2.0.0"));
    root.insert(QStringLiteral("publishedAt"), QStringLiteral("2026-12-27T08:00:00Z"));
    root.insert(QStringLiteral("notes"), QStringLiteral("用户级更新"));
    const auto item = [](const QString &platform, const QString &a, const QString &variant,
                         const QString &path, const QByteArray &body) {
        return QJsonObject{{QStringLiteral("platform"), platform},
                           {QStringLiteral("arch"), a},
                           {QStringLiteral("variant"), variant},
                           {QStringLiteral("packageVersion"), QStringLiteral("2.0.0")},
                           {QStringLiteral("path"), path},
                           {QStringLiteral("size"), static_cast<double>(body.size())},
                           {QStringLiteral("sha256"), sha256Hex(body)}};
    };
    root.insert(QStringLiteral("artifacts"),
                QJsonArray{item(QStringLiteral("linux"), arch, QStringLiteral("system-qt"), debPath, debPkg)});

    QJsonObject withBundles = root;
    withBundles.insert(QStringLiteral("userBundles"),
                       QJsonArray{item(QStringLiteral("linux"), arch, QStringLiteral("user-bundle"), ubPath, userPkg),
                                  item(QStringLiteral("linux"), otherArch, QStringLiteral("user-bundle"), ubOtherPath, userPkg)});

    FixtureHttpServer server;
    QVERIFY(server.start());
    server.setRoute(manifestRoute(), {200, QJsonDocument(withBundles).toJson(QJsonDocument::Compact)});
    server.setRoute(QStringLiteral("/updates/") + ubPath, {200, userPkg});

    updates::UpdateService service(identity);
    QVERIFY(service.identityValid());
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy dlSpy(&service, &updates::UpdateService::downloadSucceeded);
    service.setBaseUrl(server.baseUrl());
    QVERIFY(service.enabled());
    QCOMPARE(service.state(), updates::UpdateService::State::Idle);
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    QVERIFY(checkSpy.first().at(0).toBool());
    QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
    const updates::UpdateArtifact *target = service.targetArtifact();
    QVERIFY(target != nullptr);
    QCOMPARE(target->variant, QStringLiteral("user-bundle"));
    QCOMPARE(target->path, ubPath);

    service.download();
    QVERIFY(waitFor(5000, [&]() { return dlSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Ready);
    QVERIFY(service.verifiedFilePath().endsWith(QStringLiteral(".tar.gz")));
    QVERIFY(QFileInfo::exists(service.verifiedFilePath()));
    QFile downloaded(service.verifiedFilePath());
    QVERIFY(downloaded.open(QIODevice::ReadOnly));
    QCOMPARE(downloaded.readAll(), userPkg);
    QVERIFY(!service.verifiedFilePath().endsWith(QStringLiteral(".part")));

    // 第二组：清单缺匹配 userBundles（但同架构有 system-qt deb）时绝不回退到 deb。
    FixtureHttpServer server2;
    QVERIFY(server2.start());
    server2.setRoute(manifestRoute(), {200, QJsonDocument(root).toJson(QJsonDocument::Compact)});
    updates::UpdateService service2(identity);
    service2.setBaseUrl(server2.baseUrl());
    QSignalSpy checkSpy2(&service2, &updates::UpdateService::checkFinished);
    service2.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy2.size() >= 1; }));
    QVERIFY(!checkSpy2.first().at(0).toBool());
    QCOMPARE(service2.state(), updates::UpdateService::State::Failed);
    QVERIFY(service2.errorText().contains(QStringLiteral("没有提供")));
    QVERIFY(service2.targetArtifact() == nullptr);
    service2.download();
    QTest::qWait(50);
    QVERIFY(service2.verifiedFilePath().isEmpty());
}

void UpdatesTest::pendingEvaluation()
{
    using updates::PendingOutcome;
    QCOMPARE(updates::evaluatePendingInstall(QStringLiteral("1.2.0"), QString()),
             PendingOutcome::None);
    QCOMPARE(updates::evaluatePendingInstall(QStringLiteral("1.2.0"), QStringLiteral("garbage")),
             PendingOutcome::None);
    QCOMPARE(updates::evaluatePendingInstall(QStringLiteral("1.2.0"), QStringLiteral("1.2.0")),
             PendingOutcome::Completed);
    QCOMPARE(updates::evaluatePendingInstall(QStringLiteral("1.3.0"), QStringLiteral("1.2.0")),
             PendingOutcome::Superseded);
    QCOMPARE(updates::evaluatePendingInstall(QStringLiteral("1.1.0"), QStringLiteral("1.2.0")),
             PendingOutcome::StillPending);
}

void UpdatesTest::postponeDecision()
{
    const QDateTime now(QDate(2026, 11, 14), QTime(12, 0), Qt::UTC);
    QCOMPARE(updates::updatePromptPostponed(QDateTime(), now), false);   // 从未暂缓
    QCOMPARE(updates::updatePromptPostponed(now, QDateTime()), false);   // 当前时刻无效
    QCOMPARE(updates::updatePromptPostponed(now.addDays(1), now), true); // 暂缓未到期
    QCOMPARE(updates::updatePromptPostponed(now, now), false);           // 恰好到期：不再暂缓
    QCOMPARE(updates::updatePromptPostponed(now.addSecs(-1), now), false);
    QCOMPARE(static_cast<int>(updates::UpdatePostponeDays), 7);
}

void UpdatesTest::verifyInstallerFileChecks()
{
    const QByteArray body = QByteArrayLiteral("installer-content-0123456789");
    const QString path = m_dir->path() + QStringLiteral("/pkg.bin");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(body);
    file.close();
    QString error;
    QVERIFY(updates::verifyInstallerFile(path, body.size(), sha256Hex(body), &error));
    QVERIFY(!updates::verifyInstallerFile(path, body.size() + 1, sha256Hex(body), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!updates::verifyInstallerFile(path, body.size(), QString(64, QLatin1Char('0')), &error));
    QVERIFY(!updates::verifyInstallerFile(m_dir->path() + QStringLiteral("/nope.bin"), 1,
                                          sha256Hex(body), &error));
}

void UpdatesTest::settingsUpdateDefaults()
{
    Settings& settings = Settings::instance();
    QCOMPARE(Settings::defaultUpdateBaseUrl(), QStringLiteral("http://143.147.10.31:11924"));
    // 全新安装（键不存在）：默认服务器。
    QCOMPARE(settings.updateBaseUrl(), Settings::defaultUpdateBaseUrl());
    // 显式保存空串仍表示禁用。
    settings.setUpdateBaseUrl(QString());
    settings.sync();
    QCOMPARE(settings.updateBaseUrl(), QString());
    // 用户自定义地址按原样保留。
    settings.setUpdateBaseUrl(QStringLiteral("http://10.0.0.8:8080"));
    settings.sync();
    QCOMPARE(settings.updateBaseUrl(), QStringLiteral("http://10.0.0.8:8080"));
    // 暂缓时刻：默认无效，读写往返保持同一时刻。
    QCOMPARE(settings.updatePostponeUntil().isValid(), false);
    const QDateTime until(QDate(2026, 11, 21), QTime(8, 0), Qt::UTC);
    settings.setUpdatePostponeUntil(until);
    settings.sync();
    QCOMPARE(utcMs(settings.updatePostponeUntil()), utcMs(until));
    // 默认自启的一次性键：默认未初始化，写入后持久。
    QCOMPARE(settings.autostartInitialized(), false);
    settings.setAutostartInitialized(true);
    settings.sync();
    QCOMPARE(settings.autostartInitialized(), true);
}

void UpdatesTest::baseUrlNormalization()
{
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    service.setBaseUrl(QStringLiteral("  "));
    QCOMPARE(service.state(), updates::UpdateService::State::Disabled);
    service.setBaseUrl(QStringLiteral("192.168.1.10:8080"));
    QVERIFY(service.enabled());
    QVERIFY(service.baseUrl().startsWith(QStringLiteral("http://192.168.1.10:8080")));
    service.setBaseUrl(QStringLiteral("http://192.168.1.10:8080/pfx"));
    QVERIFY(service.baseUrl().endsWith(QStringLiteral("/pfx/")));
    service.setBaseUrl(QStringLiteral("ftp://192.168.1.10"));
    QCOMPARE(service.state(), updates::UpdateService::State::Disabled);
    QVERIFY(!service.errorText().isEmpty());
}

// ---------- 检查流程 ----------

void UpdatesTest::serviceCheckFindsUpdate()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(2048, 'x');
    const QString relative = QStringLiteral("files/9.9.9/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("9.9.9"), relative, artifact)});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
    QCOMPARE(finishedSpy.first().at(0).toBool(), true);
    QVERIFY(service.targetArtifact() != nullptr);
    QCOMPARE(service.targetArtifact()->path, relative);
    QCOMPARE(service.currentVersion(), QStringLiteral("1.0.0"));
}

void UpdatesTest::serviceCheckUpToDate()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(16, 'y');
    const QString relative = QStringLiteral("files/1.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("1.0.0"), relative, artifact)});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::UpToDate);
}

void UpdatesTest::serviceCheckHttpError()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    server.setRoute(manifestRoute(), {404, QByteArray()});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Failed);
    QVERIFY(service.errorText().contains(QStringLiteral("404")));
}

void UpdatesTest::serviceCheckTimeout()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    FixtureHttpServer::Response response;
    response.hang = true;
    server.setRoute(manifestRoute(), response);
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    service.setRequestTimeoutMs(300);
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Failed);
    QCOMPARE(service.errorText(), QStringLiteral("检查更新超时"));
}

void UpdatesTest::serviceCheckMissingTarget()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    // 清单只包含另一个目标（arm64/amd64 互换）。
    const QString otherArch = updates::currentBuildArch() == QStringLiteral("arm64")
        ? QStringLiteral("amd64") : QStringLiteral("arm64");
    const QByteArray artifact = QByteArray(16, 'z');
    const QString json = QStringLiteral(
        "{\"schemaVersion\":1,\"channel\":\"stable\",\"version\":\"9.9.9\","
        "\"publishedAt\":\"2026-11-13T08:00:00Z\",\"notes\":\"n\",\"artifacts\":["
        "{\"platform\":\"%1\",\"arch\":\"%2\",\"variant\":\"%3\",\"packageVersion\":\"9.9.9\","
        "\"path\":\"files/9.9.9/%1-%2-%3/pkg.deb\",\"size\":%4,\"sha256\":\"%5\"}]}")
        .arg(updates::currentBuildPlatform(), otherArch,
             makeIdentity(QStringLiteral("1.0.0")).variant)
        .arg(artifact.size())
        .arg(sha256Hex(artifact));
    server.setRoute(manifestRoute(), {200, json.toUtf8()});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Failed);
    QVERIFY(service.errorText().contains(QStringLiteral("没有提供")));
}

void UpdatesTest::serviceCheckNotConfigured()
{
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy finishedSpy(&service, &updates::UpdateService::checkFinished);
    service.checkNow();
    QVERIFY(waitFor(2000, [&]() { return finishedSpy.size() >= 1; }));
    QCOMPARE(finishedSpy.first().at(1).toString(), QStringLiteral("未配置更新服务器地址"));
    QCOMPARE(service.state(), updates::UpdateService::State::Disabled);
}

// ---------- 自动检查来源 ----------

void UpdatesTest::serviceCheckAutomaticSource()
{
    const QByteArray artifact = QByteArray(32, 's');
    const QString relative = QStringLiteral("files/9.9.9/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    const QByteArray manifestJson = buildManifestJson(QStringLiteral("9.9.9"), relative, artifact);

    // 手动检查：automatic == false。
    {
        FixtureHttpServer server;
        QVERIFY(server.start());
        server.setRoute(manifestRoute(), {200, manifestJson});
        updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
        QSignalSpy spy(&service, &updates::UpdateService::checkFinished);
        service.setBaseUrl(server.baseUrl());
        service.checkNow();
        QVERIFY(waitFor(5000, [&]() { return spy.size() >= 1; }));
        QCOMPARE(spy.first().at(2).toBool(), false);
        QCOMPARE(service.lastCheckAutomatic(), false);
    }
    // 自动检查（首查延时触发）：automatic == true。
    {
        FixtureHttpServer server;
        QVERIFY(server.start());
        server.setRoute(manifestRoute(), {200, manifestJson});
        updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
        service.setAutomaticCheckTiming(150, 3600 * 1000);
        QSignalSpy spy(&service, &updates::UpdateService::checkFinished);
        service.setBaseUrl(server.baseUrl());
        service.startAutomaticChecks();
        QVERIFY(waitFor(5000, [&]() { return spy.size() >= 1; }));
        QCOMPARE(spy.first().at(2).toBool(), true);
        QCOMPARE(service.lastCheckAutomatic(), true);
        service.stopAutomaticChecks();
    }
    // 自动检查在途时手动触发：不重复发请求，结果来源保持为自动。
    {
        FixtureHttpServer server;
        QVERIFY(server.start());
        FixtureHttpServer::Response response;
        response.body = manifestJson;
        response.delayMs = 900;  // 让自动检查保持在途
        server.setRoute(manifestRoute(), response);
        updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
        service.setAutomaticCheckTiming(100, 3600 * 1000);
        QSignalSpy spy(&service, &updates::UpdateService::checkFinished);
        service.setBaseUrl(server.baseUrl());
        service.startAutomaticChecks();
        QVERIFY(waitFor(2000, [&]() {
            return service.state() == updates::UpdateService::State::Checking;
        }));
        service.checkNow();  // 并发手动检查：不卡住、不错标
        QVERIFY(waitFor(5000, [&]() { return spy.size() >= 1; }));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.first().at(2).toBool(), true);
        QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
        service.stopAutomaticChecks();
    }
    // 首查排程后立刻停止自动检查：已排程的首查作废，不产生任何结果。
    {
        FixtureHttpServer server;
        QVERIFY(server.start());
        server.setRoute(manifestRoute(), {200, manifestJson});
        updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
        service.setAutomaticCheckTiming(150, 3600 * 1000);
        QSignalSpy spy(&service, &updates::UpdateService::checkFinished);
        service.setBaseUrl(server.baseUrl());
        service.startAutomaticChecks();
        service.stopAutomaticChecks();
        QTest::qWait(700);
        QCOMPARE(spy.size(), 0);
        QCOMPARE(service.state(), updates::UpdateService::State::Idle);
    }
    // 首查等待期间重复启动只保留一个排程，避免每次保存设置都追加请求。
    {
        FixtureHttpServer server;
        QVERIFY(server.start());
        server.setRoute(manifestRoute(), {200, manifestJson});
        updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
        service.setAutomaticCheckTiming(250, 3600 * 1000);
        QSignalSpy spy(&service, &updates::UpdateService::checkFinished);
        service.setBaseUrl(server.baseUrl());
        service.startAutomaticChecks();
        QTest::qWait(100);
        service.startAutomaticChecks();
        QVERIFY(waitFor(5000, [&]() { return spy.size() >= 1; }));
        QTest::qWait(400);
        QCOMPARE(spy.size(), 1);
        service.stopAutomaticChecks();
    }
}

void UpdatesTest::serviceAutomaticSkipsWhenReady()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(512, 'r');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("2.0.0"), relative, artifact)});
    server.setRoute(QStringLiteral("/updates/") + relative, {200, artifact});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy doneSpy(&service, &updates::UpdateService::downloadSucceeded);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return doneSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Ready);
    // Ready 状态下自动检查不得重复发起。
    service.setAutomaticCheckTiming(150, 3600 * 1000);
    service.startAutomaticChecks();
    QTest::qWait(700);
    QCOMPARE(checkSpy.size(), 1);
    QCOMPARE(service.state(), updates::UpdateService::State::Ready);
    service.stopAutomaticChecks();
}

// ---------- 下载流程 ----------

void UpdatesTest::serviceDownloadSucceeds()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(4096, 'a');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("2.0.0"), relative, artifact)});
    server.setRoute(QStringLiteral("/updates/") + relative, {200, artifact});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy doneSpy(&service, &updates::UpdateService::downloadSucceeded);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return doneSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Ready);
    const QString path = service.verifiedFilePath();
    QVERIFY(!path.isEmpty());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), artifact);
    QVERIFY(!QFile::exists(path + QStringLiteral(".part")));
}

void UpdatesTest::serviceDownloadHashMismatch()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(2048, 'b');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    QByteArray manifest = buildManifestJson(QStringLiteral("2.0.0"), relative, artifact);
    manifest.replace(sha256Hex(artifact).toLatin1(), QString(64, QLatin1Char('1')).toLatin1());
    server.setRoute(manifestRoute(), {200, manifest});
    server.setRoute(QStringLiteral("/updates/") + relative, {200, artifact});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy failSpy(&service, &updates::UpdateService::downloadFailed);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return failSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
    QVERIFY(service.errorText().contains(QStringLiteral("校验")));
    QVERIFY(service.verifiedFilePath().isEmpty());
}

void UpdatesTest::serviceDownloadSizeMismatch()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(1024, 'c');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    QByteArray manifest = buildManifestJson(QStringLiteral("2.0.0"), relative, artifact);
    manifest.replace(QStringLiteral("\"size\": 1024").toLatin1(),
                     QStringLiteral("\"size\": 2048").toLatin1());
    server.setRoute(manifestRoute(), {200, manifest});
    server.setRoute(QStringLiteral("/updates/") + relative, {200, artifact});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy failSpy(&service, &updates::UpdateService::downloadFailed);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return failSpy.size() >= 1; }));
    QVERIFY(service.errorText().contains(QStringLiteral("大小不符")));
}

void UpdatesTest::serviceDownloadCancel()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(4096, 'd');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("2.0.0"), relative, artifact)});
    FixtureHttpServer::Response partial;
    partial.body = artifact;
    partial.partialBytes = 64;  // 只发一小段后停住，模拟慢速下载
    server.setRoute(QStringLiteral("/updates/") + relative, partial);
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy failSpy(&service, &updates::UpdateService::downloadFailed);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return service.state() == updates::UpdateService::State::Downloading; }));
    service.cancelDownload();
    QVERIFY(waitFor(5000, [&]() { return failSpy.size() >= 1; }));
    QCOMPARE(failSpy.first().at(0).toString(), QStringLiteral("下载已取消"));
    QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
    QDir cache(m_dir->path() + QStringLiteral("/updates/cache"));
    QCOMPARE(cache.entryList(QDir::Files).size(), 0);
}

void UpdatesTest::serviceDownloadStall()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(4096, 'e');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(), {200, buildManifestJson(QStringLiteral("2.0.0"), relative, artifact)});
    FixtureHttpServer::Response partial;
    partial.body = artifact;
    partial.partialBytes = 64;
    server.setRoute(QStringLiteral("/updates/") + relative, partial);
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    service.setStallTimeoutMs(300);
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy failSpy(&service, &updates::UpdateService::downloadFailed);
    service.setBaseUrl(server.baseUrl());
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    service.download();
    QVERIFY(waitFor(5000, [&]() { return failSpy.size() >= 1; }));
    QVERIFY(service.errorText().contains(QStringLiteral("没有进展")));
}

void UpdatesTest::serviceRespectsBasePrefix()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray artifact = QByteArray(64, 'f');
    const QString relative = QStringLiteral("files/2.0.0/%1-%2-%3/pkg%4")
        .arg(updates::currentBuildPlatform(), updates::currentBuildArch(),
             makeIdentity(QStringLiteral("1.0.0")).variant, artifactSuffix());
    server.setRoute(manifestRoute(QStringLiteral("/pfx")),
                    {200, buildManifestJson(QStringLiteral("2.0.0"), relative, artifact)});
    server.setRoute(QStringLiteral("/pfx/updates/") + relative, {200, artifact});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    QSignalSpy doneSpy(&service, &updates::UpdateService::downloadSucceeded);
    service.setBaseUrl(server.baseUrl() + QStringLiteral("/pfx"));
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::UpdateAvailable);
    service.download();
    QVERIFY(waitFor(5000, [&]() { return doneSpy.size() >= 1; }));
    QCOMPARE(service.state(), updates::UpdateService::State::Ready);
}

void UpdatesTest::installerHandOffFake()
{
    const QString packagePath = m_dir->path() + QStringLiteral("/pkg")
        + (updates::currentBuildPlatform() == QStringLiteral("linux")
               ? QStringLiteral(".deb") : QStringLiteral(".exe"));
    QFile package(packagePath);
    QVERIFY(package.open(QIODevice::WriteOnly));
    package.write("pkg");
    package.close();

    QString scriptPath;
#ifdef Q_OS_WIN
    scriptPath = m_dir->path() + QStringLiteral("/fake-installer.bat");
    QFile script(scriptPath);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
    script.write("@echo off\r\n>\"%~dp0update-marker.txt\" echo %1\r\n");
    script.close();
#else
    scriptPath = m_dir->path() + QStringLiteral("/fake-installer.sh");
    QFile script(scriptPath);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
    script.write("#!/bin/sh\nprintf '%s' \"$1\" > \"$(dirname \"$0\")/update-marker.txt\"\n");
    script.close();
#endif
    qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", scriptPath.toUtf8());
    QString error;
    QVERIFY2(updates::handOffToInstaller(packagePath, &error), qPrintable(error));
    const QString markerPath = QFileInfo(scriptPath).absolutePath() + QStringLiteral("/update-marker.txt");
    bool appeared = false;
    for (int i = 0; i < 100 && !appeared; ++i) {
        QTest::qSleep(50);
        QCoreApplication::processEvents();
        QFile marker(markerPath);
        if (marker.exists() && marker.open(QIODevice::ReadOnly)) {
            const QString content = QString::fromUtf8(marker.readAll()).trimmed();
            if (content.contains(QStringLiteral("pkg"))) appeared = true;
        }
    }
    QVERIFY2(appeared, "fake installer marker not found");
    // 文件不存在时交接必须失败。
    QVERIFY(!updates::handOffToInstaller(m_dir->path() + QStringLiteral("/no-such-file.deb"), &error));
}

#include <QJsonArray>

namespace {

QJsonObject makeManifestItem(const QString &platform, const QString &arch, const QString &variant,
                            const QString &version, const QString &path, const QByteArray &bytes)
{
    return QJsonObject{
        {QStringLiteral("platform"), platform},
        {QStringLiteral("arch"), arch},
        {QStringLiteral("variant"), variant},
        {QStringLiteral("packageVersion"), version},
        {QStringLiteral("path"), path},
        {QStringLiteral("size"), static_cast<double>(bytes.size())},
        {QStringLiteral("sha256"), sha256Hex(bytes)}
    };
}

QJsonObject makeBaseManifest(const QJsonArray &artifacts, const QString &version = QStringLiteral("2.0.0"))
{
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("channel"), QStringLiteral("stable"));
    root.insert(QStringLiteral("version"), version);
    root.insert(QStringLiteral("publishedAt"), QStringLiteral("2026-12-27T08:00:00Z"));
    root.insert(QStringLiteral("notes"), QStringLiteral("测试公告"));
    root.insert(QStringLiteral("artifacts"), artifacts);
    return root;
}

QByteArray toCompactJson(const QJsonObject &obj)
{
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QString writeFileBytes(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
    const bool ok = file.write(bytes) == bytes.size();
    file.close();
    return ok ? path : QString();
}

updates::UpdateJob makeTestJob(const QString &dataDir, const QString &kind,
                              const QString &packageFileName, const QByteArray &packageBytes,
                              qint64 oldPid)
{
    updates::UpdateJob job;
    job.schemaVersion = 1;
    job.jobId = QStringLiteral("0123456789abcdef0123456789abcdef");
    job.kind = kind;
    job.targetVersion = QStringLiteral("2.0.0");
    job.platform = kind == QStringLiteral("setup") ? QStringLiteral("windows") : QStringLiteral("linux");
    job.variant = kind;
    job.arch = QStringLiteral("amd64");
    job.packagePath = QDir::cleanPath(QDir(dataDir).filePath(QStringLiteral("updates/cache/") + packageFileName));
    job.packageSize = packageBytes.size();
    job.packageSha256 = sha256Hex(packageBytes);
    job.oldPid = oldPid;
    job.dataDir = QDir::cleanPath(QDir(dataDir).absolutePath());
    job.lockFilePath = QDir::cleanPath(QDir(job.dataDir).filePath(QStringLiteral(".kylinmemo.lock")));
    job.installDir = QDir::cleanPath(QDir(job.dataDir).filePath(QStringLiteral("install-target")));
    job.helperWorkDir = updates::expectedHelperWorkDir(job.dataDir, job.jobId);
    job.relaunch = false;
    job.waitExitTimeoutMs = 8000;
    job.installTimeoutMs = 15000;
    job.sourceUrl = QStringLiteral("http://192.168.10.20:11924/updates/");
    return job;
}

QString createFakeInstallerScript(const QString &dir, int exitCode, bool writeMarker, bool waitForRelease = false)
{
#ifdef Q_OS_WIN
    const QString path = QDir(dir).filePath(QStringLiteral("fake-helper-test.bat"));
    QByteArray script = "@echo off\r\n";
    if (waitForRelease)
        script += "(echo ready)> \"%~dp0fake-ready.txt\" || exit /b 8\r\n"
                  "for /l %%I in (1,1,12) do (\r\n"
                  "  if exist \"%~dp0fake-release.txt\" goto released\r\n"
                  "  ping -n 2 127.0.0.1 > nul\r\n"
                  ")\r\n"
                  "exit /b 8\r\n"
                  ":released\r\n";
    if (writeMarker)
        script += "(echo ran)> \"%~dp0fake-marker.txt\"\r\n";
    script += "exit /b " + QByteArray::number(exitCode) + "\r\n";
    writeFileBytes(path, script);
#else
    const QString path = QDir(dir).filePath(QStringLiteral("fake-helper-test.sh"));
    QByteArray script = "#!/bin/sh\n";
    if (waitForRelease)
        script += "dir=$(dirname \"$0\")\n"
                  "printf 'ready' > \"$dir/fake-ready.txt\" || exit 8\n"
                  "attempt=0\n"
                  "while [ ! -f \"$dir/fake-release.txt\" ]; do\n"
                  "  [ \"$attempt\" -lt 240 ] || exit 8\n"
                  "  attempt=$((attempt + 1))\n"
                  "  sleep 0.05\n"
                  "done\n";
    if (writeMarker) script += "printf 'ran' > \"$(dirname \"$0\")/fake-marker.txt\"\n";
    script += "exit " + QByteArray::number(exitCode) + "\n";
    writeFileBytes(path, script);
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                          | QFileDevice::ReadGroup | QFileDevice::ExeGroup);
#endif
    return path;
}

QString fakeMarkerPath(const QString &scriptPath)
{
    return QDir(QFileInfo(scriptPath).absolutePath()).filePath(QStringLiteral("fake-marker.txt"));
}

struct CoordinatorEnv {
    QString rootDir;
    QString dataDir;
    QString packagePath;
    QByteArray packageBytes;
    updates::PackageKind kind = updates::PackageKind::WindowsSetup;
    QString platform = QStringLiteral("windows");
    QString arch = QStringLiteral("amd64");
    QString variant = QStringLiteral("setup");
    QString fileName = QStringLiteral("pkg-setup.exe");

    QStringList events;
    bool localSaveOk = true;
    bool backupOk = true;
    bool verifyOk = true;
    bool useRealFileVerify = true;
    bool pendingWriteOk = true;
    bool helperLaunchOk = true;
    bool externalLaunchOk = true;
    bool pendingSaved = false;
    bool lastJobJsonValid = false;
    int unfreezeCount = 0;
    int quitCount = 0;
    int helperCalls = 0;
    int externalCalls = 0;
    int browserOpens = 0;
    int backupCounter = 0;
    updates::UpdateJob lastJob;
    QString lastLaunchFile;
    updates::InstallCoordinator::HandoffMode lastExternalMode =
        updates::InstallCoordinator::HandoffMode::ManualReveal;

    void init(const QString &dir, updates::PackageKind packageKind)
    {
        kind = packageKind;
        rootDir = dir;
        dataDir = QDir::cleanPath(QDir(dir).filePath(QStringLiteral("data")));
        QDir().mkpath(QDir(dataDir).filePath(QStringLiteral("updates/cache")));
        switch (kind) {
        case updates::PackageKind::WindowsSetup:
            platform = QStringLiteral("windows"); variant = QStringLiteral("setup");
            fileName = QStringLiteral("pkg-setup.exe");
            packageBytes = QByteArray("MZ", 2) + QByteArray(128, 's');
            break;
        case updates::PackageKind::Deb:
            platform = QStringLiteral("linux"); variant = QStringLiteral("system-qt");
            fileName = QStringLiteral("pkg.deb");
            packageBytes = QByteArray("!<arch>\n", 8) + QByteArray(128, 'd');
            break;
        case updates::PackageKind::UserBundleTar:
            platform = QStringLiteral("linux"); variant = QStringLiteral("user-bundle");
            fileName = QStringLiteral("pkg-user.tar.gz");
            packageBytes = QByteArray("\x1f\x8b", 2) + QByteArray(128, 'u');
            break;
        case updates::PackageKind::WindowsZip:
            platform = QStringLiteral("windows"); variant = QStringLiteral("portable");
            fileName = QStringLiteral("pkg.zip");
            packageBytes = QByteArray("PK\x03\x04", 4) + QByteArray(128, 'z');
            break;
        }
        packagePath = QDir(dataDir).filePath(QStringLiteral("updates/cache/") + fileName);
        writeFileBytes(packagePath, packageBytes);
    }

    updates::UpdateArtifact artifact(const QString &version = QStringLiteral("2.0.0")) const
    {
        updates::UpdateArtifact a;
        a.platform = platform;
        a.arch = arch;
        a.variant = variant;
        a.packageVersion = version;
        a.path = QStringLiteral("files/%1/%2-%3-%4/%5")
                     .arg(version, platform, arch, variant, fileName);
        a.size = packageBytes.size();
        a.sha256 = sha256Hex(packageBytes);
        return a;
    }

    void attach(updates::InstallCoordinator *coord, int timeoutMs = 8000, int quietMs = 120)
    {
        updates::InstallCoordinator::Hooks hooks;
        hooks.localSave = [this](QString *error) -> bool {
            events << QStringLiteral("localSave");
            if (!localSaveOk) { if (error) *error = QStringLiteral("note-save-failed"); return false; }
            return true;
        };
        hooks.freezeUi = [this]() { events << QStringLiteral("freezeUi"); };
        hooks.unfreezeUi = [this]() { events << QStringLiteral("unfreezeUi"); ++unfreezeCount; };
        hooks.exportBackup = [this](const QString &, QString *backupPathOut, QString *error) -> bool {
            events << QStringLiteral("backup");
            if (!backupOk) { if (error) *error = QStringLiteral("backup-disk-full"); return false; }
            ++backupCounter;
            const QString path = QDir(dataDir).filePath(
                QStringLiteral("updates/backups/b-%1.klb").arg(backupCounter));
            writeFileBytes(path, QByteArray("klb-backup"));
            if (backupPathOut) *backupPathOut = path;
            return true;
        };
        hooks.verifyPackage = [this](const QString &path, const updates::UpdateArtifact &art,
                                     updates::PackageKind pk, QString *error) -> bool {
            events << QStringLiteral("verify");
            if (!verifyOk) { if (error) *error = QStringLiteral("verify-hash-bad"); return false; }
            if (useRealFileVerify) return updates::verifyPackageFile(path, art.size, art.sha256, pk, error);
            return true;
        };
        hooks.prepareJobPaths = [this](updates::UpdateJob *job, QString *) -> bool {
            events << QStringLiteral("prepareJob");
            if (!job) return false;
            job->dataDir = dataDir;
            job->lockFilePath = QDir(dataDir).filePath(QStringLiteral(".kylinmemo.lock"));
            job->installDir = QDir(rootDir).filePath(QStringLiteral("install-target"));
            job->relaunch = false;
            return true;
        };
        hooks.savePendingSettings = [this](const updates::UpdateJob &, QString *error) -> bool {
            events << QStringLiteral("savePending");
            if (!pendingWriteOk) {
                pendingSaved = true;
                if (error) *error = QStringLiteral("settings-sync-error");
                return false;
            }
            pendingSaved = true;
            return true;
        };
        hooks.clearPendingSettings = [this]() {
            events << QStringLiteral("clearPending");
            pendingSaved = false;
        };
        hooks.launchHelper = [this](const updates::UpdateJob &job, const QString &jobFilePath,
                                    QString *error) -> bool {
            events << QStringLiteral("launchHelper");
            ++helperCalls;
            lastJob = job;
            lastLaunchFile = jobFilePath;
            QFile jf(jobFilePath);
            if (jf.open(QIODevice::ReadOnly)) {
                updates::UpdateJob parsed;
                lastJobJsonValid = updates::parseUpdateJobJson(jf.readAll(), &parsed, nullptr)
                    && parsed.jobId == job.jobId && parsed.targetVersion == job.targetVersion
                    && parsed.packageSha256 == job.packageSha256;
            }
            if (!helperLaunchOk) { if (error) *error = QStringLiteral("helper-spawn-failed"); return false; }
            return true;
        };
        hooks.launchExternal = [this](const QString &, updates::InstallCoordinator::HandoffMode mode,
                                      QString *error) -> bool {
            ++externalCalls;
            lastExternalMode = mode;
            events << (mode == updates::InstallCoordinator::HandoffMode::ExternalDeb
                           ? QStringLiteral("launchDeb") : QStringLiteral("reveal"));
            if (!externalLaunchOk) { if (error) *error = QStringLiteral("external-failed"); return false; }
            return true;
        };
        hooks.requestQuit = [this]() { events << QStringLiteral("quit"); ++quitCount; };
        hooks.openBrowser = [this]() { events << QStringLiteral("openBrowser"); ++browserOpens; };
        coord->setHooks(hooks);
        coord->setTimeoutMs(timeoutMs);
        coord->setQuietWindowMs(quietMs);
        coord->setCommitDelayMs(20);
        coord->setBrowserFallbackDelayMs(100);
        coord->setPresenceWindowMs(30000);
    }
};

QJsonObject pollClient(updates::InstallCoordinator *coord, const QString &clientId,
                       int *status = nullptr, int dirtyMode = -1)
{
    QJsonObject body{{QStringLiteral("clientId"), clientId}};
    if (dirtyMode >= 0) body.insert(QStringLiteral("dirty"), dirtyMode == 1);
    int localStatus = 0;
    const QJsonObject result = coord->poll(body, &localStatus);
    if (status) *status = localStatus;
    return result;
}

QJsonObject ackClient(updates::InstallCoordinator *coord, const QString &clientId,
                      bool ok = true, int *status = nullptr, const QString &message = QString())
{
    QJsonObject body{{QStringLiteral("clientId"), clientId},
                     {QStringLiteral("handshakeId"), coord->handshakeId()},
                     {QStringLiteral("ok"), ok}};
    if (!message.isEmpty()) body.insert(QStringLiteral("message"), message);
    int localStatus = 0;
    const QJsonObject result = coord->ack(body, &localStatus);
    if (status) *status = localStatus;
    return result;
}

} // namespace

void UpdatesTest::userBundleManifestRules()
{
    const QByteArray ubBytes = QByteArray("\x1f\x8b", 2) + QByteArray(32, 'a');
    const QByteArray debBytes = QByteArray("!<arch>\n", 8) + QByteArray(32, 'b');
    const QString armUbPath = QStringLiteral("files/2.0.0/linux-arm64-user-bundle/kylinmemo_2.0.0_arm64_user-bundle.tar.gz");
    const QString amdUbPath = QStringLiteral("files/2.0.0/linux-amd64-user-bundle/kylinmemo_2.0.0_amd64_user-bundle.tar.gz");
    const QString debPath = QStringLiteral("files/2.0.0/linux-arm64-system-qt/kylinmemo_2.0.0_arm64.deb");
    const QJsonArray artifacts{
        makeManifestItem(QStringLiteral("linux"), QStringLiteral("arm64"),
                         QStringLiteral("system-qt"), QStringLiteral("2.0.0"), debPath, debBytes)
    };
    const QJsonArray bundles{
        makeManifestItem(QStringLiteral("linux"), QStringLiteral("arm64"),
                         QStringLiteral("user-bundle"), QStringLiteral("2.0.0"), armUbPath, ubBytes),
        makeManifestItem(QStringLiteral("linux"), QStringLiteral("amd64"),
                         QStringLiteral("user-bundle"), QStringLiteral("2.0.0"), amdUbPath, ubBytes)
    };

    QJsonObject root = makeBaseManifest(artifacts);
    root.insert(QStringLiteral("userBundles"), bundles);
    QString error;
    const updates::UpdateManifest parsed = updates::parseManifest(toCompactJson(root), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(parsed.userBundles.size(), 2);
    const updates::UpdateArtifact *armUb = parsed.findArtifact(
        QStringLiteral("linux"), QStringLiteral("arm64"), QStringLiteral("user-bundle"));
    QVERIFY(armUb != nullptr);
    QCOMPARE(armUb->path, armUbPath);
    QVERIFY(parsed.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                QStringLiteral("system-qt")) != nullptr);
    QVERIFY(parsed.findArtifact(QStringLiteral("linux"), QStringLiteral("amd64"),
                                QStringLiteral("user-bundle")) != nullptr);
    QVERIFY(parsed.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                QStringLiteral("bundled-qt")) == nullptr);

    root.insert(QStringLiteral("userBundles"), QJsonArray());
    const updates::UpdateManifest emptyBundles = updates::parseManifest(toCompactJson(root), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(emptyBundles.userBundles.isEmpty());
    QVERIFY(emptyBundles.findArtifact(QStringLiteral("linux"), QStringLiteral("arm64"),
                                      QStringLiteral("user-bundle")) == nullptr);

    auto expectFail = [](const QJsonObject &obj, const char *label) {
        QString err;
        const updates::UpdateManifest m = updates::parseManifest(toCompactJson(obj), &err);
        QVERIFY2(!err.isEmpty(), label);
        QVERIFY2(m.artifacts.isEmpty(), label);
        QVERIFY2(m.userBundles.isEmpty(), label);
    };

    for (const QJsonValue &badPool : QList<QJsonValue>{QJsonObject(), QJsonValue::Null,
                                                       QStringLiteral("x"), 42, QJsonArray{1}}) {
        QJsonObject bad = makeBaseManifest(artifacts);
        bad.insert(QStringLiteral("userBundles"), badPool);
        expectFail(bad, "userBundles pool type");
    }
    for (const QJsonValue &badSize : QList<QJsonValue>{QJsonValue(-1), QJsonValue(1.5),
                                                       QJsonValue(QStringLiteral("12")), QJsonValue(1e300)}) {
        QJsonObject item = bundles.at(0).toObject();
        item.insert(QStringLiteral("size"), badSize);
        QJsonObject bad = makeBaseManifest(artifacts);
        bad.insert(QStringLiteral("userBundles"), QJsonArray{item});
        expectFail(bad, "userBundles size");
    }
    const QList<QPair<QString, QJsonValue>> fieldCases = {
        {QStringLiteral("variant"), QJsonValue(QStringLiteral("system-qt"))},
        {QStringLiteral("variant"), QJsonValue(QStringLiteral("setup"))},
        {QStringLiteral("platform"), QJsonValue(QStringLiteral("windows"))},
        {QStringLiteral("arch"), QJsonValue(QStringLiteral("x86"))},
        {QStringLiteral("packageVersion"), QJsonValue(QStringLiteral("1.9.9"))},
        {QStringLiteral("sha256"), QJsonValue(QStringLiteral("zz"))},
        {QStringLiteral("path"), QJsonValue(QStringLiteral("files/2.0.0/linux-arm64-user-bundle/../evil.tar.gz"))},
        {QStringLiteral("path"), QJsonValue(QStringLiteral("/tmp/evil.tar.gz"))}
    };
    for (const auto &entry : fieldCases) {
        QJsonObject item = bundles.at(0).toObject();
        item.insert(entry.first, entry.second);
        QJsonObject bad = makeBaseManifest(artifacts);
        bad.insert(QStringLiteral("userBundles"), QJsonArray{item});
        expectFail(bad, "userBundles field rule");
    }
    {
        QJsonObject dup = bundles.at(0).toObject();
        dup.insert(QStringLiteral("path"), amdUbPath);
        QJsonObject bad = makeBaseManifest(artifacts);
        bad.insert(QStringLiteral("userBundles"), QJsonArray{bundles.at(0).toObject(), dup});
        expectFail(bad, "duplicate userBundles");
    }
    {
        QJsonObject badUb = makeManifestItem(QStringLiteral("linux"), QStringLiteral("arm64"),
                                            QStringLiteral("user-bundle"), QStringLiteral("2.0.0"),
                                            armUbPath, ubBytes);
        QJsonObject bad = makeBaseManifest(QJsonArray{artifacts.at(0), badUb});
        bad.insert(QStringLiteral("userBundles"), bundles);
        expectFail(bad, "user-bundle in artifacts rejected");
    }
}

void UpdatesTest::serviceUserBundleRejectsFallbackAndRedirects()
{
    FixtureHttpServer server;
    QVERIFY(server.start());
    const QByteArray okBody = buildManifestJson(QStringLiteral("9.9.9"),
        QStringLiteral("files/9.9.9/pkg") + artifactSuffix(), QByteArray("pkg"));
    FixtureHttpServer::Response redirectManifest{302, QByteArray(), 0, false, false, -1};
    redirectManifest.location = QByteArray("http://127.0.0.1:") + QByteArray::number(server.port())
        + "/moved-manifest.json";
    server.setRoute(manifestRoute(), redirectManifest);
    server.setRoute(QStringLiteral("/moved-manifest.json"), {200, okBody});
    updates::UpdateService service(makeIdentity(QStringLiteral("1.0.0")));
    service.setBaseUrl(server.baseUrl());
    QSignalSpy checkSpy(&service, &updates::UpdateService::checkFinished);
    service.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy.size() >= 1; }));
    QVERIFY(!checkSpy.first().at(0).toBool());
    QCOMPARE(service.state(), updates::UpdateService::State::Failed);
    QVERIFY(service.errorText().contains(QStringLiteral("重定向")));
    QCOMPARE(server.hitCount(QStringLiteral("/moved-manifest.json")), 0);

    FixtureHttpServer server2;
    QVERIFY(server2.start());
    const QString rel = QStringLiteral("files/9.9.9/%1/%2")
        .arg(makeIdentity(QStringLiteral("1.0.0")).targetKey(), QStringLiteral("pkg") + artifactSuffix());
    const QByteArray pkgBody = QByteArray(32, 'p');
    server2.setRoute(manifestRoute(),
                     {200, buildManifestJson(QStringLiteral("9.9.9"), rel, pkgBody)});
    FixtureHttpServer::Response redirectPkg{302, QByteArray(), 0, false, false, -1};
    redirectPkg.location = QByteArray("http://127.0.0.1:") + QByteArray::number(server2.port())
        + "/moved-pkg";
    server2.setRoute(QStringLiteral("/updates/") + rel, redirectPkg);
    server2.setRoute(QStringLiteral("/moved-pkg"), {200, pkgBody});

    updates::UpdateService dlService(makeIdentity(QStringLiteral("1.0.0")));
    dlService.setBaseUrl(server2.baseUrl());
    QSignalSpy checkSpy2(&dlService, &updates::UpdateService::checkFinished);
    dlService.checkNow();
    QVERIFY(waitFor(5000, [&]() { return checkSpy2.size() >= 1; }));
    QVERIFY(checkSpy2.first().at(0).toBool());
    QSignalSpy failSpy(&dlService, &updates::UpdateService::downloadFailed);
    dlService.download();
    QVERIFY(waitFor(5000, [&]() { return failSpy.size() >= 1; }));
    QVERIFY(failSpy.first().at(0).toString().contains(QStringLiteral("重定向")));
    QCOMPARE(server2.hitCount(QStringLiteral("/moved-pkg")), 0);
    QVERIFY(dlService.verifiedFilePath().isEmpty());
    const QStringList cachedFiles = QDir(m_dir->path() + QStringLiteral("/updates/cache"))
                                        .entryList(QDir::Files);
    QVERIFY(cachedFiles.isEmpty());
}

void UpdatesTest::strictPackageVerificationRules()
{
    using updates::PackageKind;
    struct GoodCase { const char *name; QByteArray magic; PackageKind kind; };
    const QList<GoodCase> goods = {
        {"a.exe", QByteArray("MZ", 2) + QByteArray(20, 'x'), PackageKind::WindowsSetup},
        {"a.zip", QByteArray("PK\x03\x04", 4) + QByteArray(20, 'x'), PackageKind::WindowsZip},
        {"a.deb", QByteArray("!<arch>\n", 8) + QByteArray(20, 'x'), PackageKind::Deb},
        {"a.tar.gz", QByteArray("\x1f\x8b", 2) + QByteArray(20, 'x'), PackageKind::UserBundleTar}
    };
    QString error;
    for (const GoodCase &g : goods) {
        const QString path = writeFileBytes(m_dir->path() + QLatin1Char('/') + g.name, g.magic);
        QVERIFY(!path.isEmpty());
        QVERIFY2(updates::verifyPackageFile(path, g.magic.size(), sha256Hex(g.magic), g.kind, &error),
                 qPrintable(error));
        QVERIFY(!updates::verifyPackageFile(path, g.magic.size() + 1, sha256Hex(g.magic), g.kind, &error));
        QVERIFY(!updates::verifyPackageFile(path, g.magic.size(), QString(64, QLatin1Char('0')), g.kind, &error));
        QVERIFY(!updates::verifyPackageFile(m_dir->path() + "/missing" + g.name, g.magic.size(),
                                            sha256Hex(g.magic), g.kind, &error));
        const PackageKind wrongKind = g.kind == PackageKind::Deb ? PackageKind::WindowsSetup
                                                               : PackageKind::Deb;
        QVERIFY(!updates::verifyPackageFile(path, g.magic.size(), sha256Hex(g.magic), wrongKind, &error));
    }
    const QByteArray emptyZip = QByteArray("PK\x05\x06", 4) + QByteArray(18, 0);
    const QString fakeZip = writeFileBytes(m_dir->path() + "/empty.zip", emptyZip);
    QVERIFY(!updates::verifyPackageFile(fakeZip, emptyZip.size(), sha256Hex(emptyZip), PackageKind::WindowsZip));
    const QByteArray badExe = QByteArray("NOPE", 4);
    const QString fakeExe = writeFileBytes(m_dir->path() + "/bad.exe", badExe);
    QVERIFY(!updates::verifyPackageFile(fakeExe, badExe.size(), sha256Hex(badExe), PackageKind::WindowsSetup));
#ifndef Q_OS_WIN
    const QByteArray realBytes("MZreal", 6);
    const QString realPath = writeFileBytes(m_dir->path() + "/real.exe", realBytes);
    const QString linkPath = m_dir->path() + "/link.exe";
    QVERIFY(QFile::link(realPath, linkPath));
    QVERIFY(!updates::verifyPackageFile(linkPath, 6, sha256Hex(realBytes), PackageKind::WindowsSetup));
    QVERIFY(!updates::verifyInstallerFile(linkPath, 6, sha256Hex(realBytes), &error));
#endif
}

void UpdatesTest::tarListingValidationRules()
{
    const QString version = QStringLiteral("1.4.0");
    const QString arch = QStringLiteral("arm64");
    const QString top = QStringLiteral("kylinmemo_1.4.0_arm64_user-bundle");
    const QStringList files = {
        QStringLiteral("bin/kylinmemo"),
        QStringLiteral("lib/kylinmemo/kylinmemo"),
        QStringLiteral("lib/kylinmemo/kylinmemo-updater"),
        QStringLiteral("bin/kylinmemo-setup.sh"),
        QStringLiteral("bin/payload.sh"),
        QStringLiteral(".kylinmemo-files"),
        QStringLiteral("share/kylinmemo/install-info.json"),
        QStringLiteral("share/kylinmemo/web/index.html"),
        QStringLiteral("安装麒麟备忘录")
    };
    QStringList lines{top + QLatin1Char('/')};
    for (const QString &f : files) lines.append(top + QLatin1Char('/') + f);
    const QByteArray good = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    QString error;
    QVERIFY2(updates::validateUserBundleTarListing(good, version, arch, &error), qPrintable(error));

    QVERIFY(!updates::validateUserBundleTarListing(good + "../evil\n", version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + top.toUtf8() + "/../evil\n", version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + "/etc/passwd\n", version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + (top + QStringLiteral("\\evil\n")).toUtf8(),
                                                   version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + QByteArray("evil-top/kylinmemo\n"), version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(
        good + (top + QStringLiteral("/bin/kylinmemo\n")).toUtf8(), version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + QByteArray("kylinmemo_1.4.1_arm64_user-bundle/x\n"),
                                                   version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(good + (top + QStringLiteral("/bad\tname\n")).toUtf8(),
                                                   version, arch));
    const QByteArray badUtf8 = good + QByteArray("\xff\xfe\n", 3);
    QVERIFY(!updates::validateUserBundleTarListing(badUtf8, version, arch));
    QVERIFY(!updates::validateUserBundleTarListing(QByteArray(), version, arch));
    QByteArray withNul = good;
    withNul.insert(5, '\0');
    QVERIFY(!updates::validateUserBundleTarListing(withNul, version, arch));

    QStringList withoutHelper = lines;
    withoutHelper.removeOne(top + QStringLiteral("/lib/kylinmemo/kylinmemo-updater"));
    QVERIFY(!updates::validateUserBundleTarListing(
        (withoutHelper.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8(), version, arch));
    QStringList withoutManifest = lines;
    withoutManifest.removeAll(top + QStringLiteral("/.kylinmemo-files"));
    QVERIFY(!updates::validateUserBundleTarListing(
        (withoutManifest.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8(), version, arch));

#ifdef Q_OS_LINUX
    const QString archivePath = m_dir->path() + QStringLiteral("/pkg.tar.gz");
    {
        // 旧版容器的 Qt 可能按 ASCII 写文件名；夹具必须先生成真正的 UTF-8 成员。
        auto *previousCodec = QTextCodec::codecForLocale();
        QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
        struct CodecRestore {
            QTextCodec *previous;
            explicit CodecRestore(QTextCodec *codec) : previous(codec) {}
            ~CodecRestore() { QTextCodec::setCodecForLocale(previous); }
        } restoreCodec(previousCodec);
        const QTemporaryDir srcRoot(QDir(m_dir->path()).filePath(QStringLiteral("tar-src-XXXXXX")));
        QVERIFY(srcRoot.isValid());
        const QString srcTop = QDir(srcRoot.path()).filePath(top);
        for (const QString &f : files) {
            const QByteArray content = QByteArray("data-for-") + f.toUtf8();
            QVERIFY(!writeFileBytes(srcTop + QLatin1Char('/') + f, content).isEmpty());
        }
        QVERIFY(QProcess::execute(QStringLiteral("tar"),
                                 {QStringLiteral("-czf"), archivePath, QStringLiteral("-C"), srcRoot.path(), top}) == 0);
    }
    // 模拟没有 UTF-8 locale 的父进程；归档校验应仍能精确读取中文成员名。
    const QByteArray previousLocale = qgetenv("LC_ALL");
    QVERIFY(qputenv("LC_ALL", QByteArrayLiteral("C")));
    QByteArray listing;
    const bool valid = updates::checkUserBundleTarArchive(archivePath, version, arch, 20000, &error, &listing);
    if (previousLocale.isNull()) qunsetenv("LC_ALL");
    else qputenv("LC_ALL", previousLocale);
    QVERIFY2(valid, qPrintable(error));
    QVERIFY(listing.split('\n').contains((top + QLatin1Char('/') + files.last()).toUtf8()));
    QVERIFY(!updates::checkUserBundleTarArchive(archivePath, QStringLiteral("1.4.1"), arch, 20000, &error));
    QFile corrupt(archivePath);
    QVERIFY(corrupt.open(QIODevice::ReadOnly));
    const QByteArray original = corrupt.readAll();
    corrupt.close();
    QVERIFY(original.size() > 64);
    QVERIFY(!writeFileBytes(archivePath, original.left(original.size() / 3)).isEmpty());
    QVERIFY(!updates::checkUserBundleTarArchive(archivePath, version, arch, 20000, &error));
#endif
}

void UpdatesTest::updateJobContainmentRules()
{
    const QString dataDir = QDir::cleanPath(m_dir->path() + QStringLiteral("/data"));
    const QByteArray pkg = QByteArray("MZ", 2) + QByteArray(40, 'p');
    const QString pkgPath = writeFileBytes(
        QDir(dataDir).filePath(QStringLiteral("updates/cache/pkg.exe")), pkg);
    QVERIFY(!pkgPath.isEmpty());
    updates::UpdateJob job = makeTestJob(dataDir, QStringLiteral("setup"),
                                         QStringLiteral("pkg.exe"), pkg, 4321);
    QVERIFY(updates::isCleanAbsolutePath(job.dataDir));

    QString error;
    updates::UpdateJob roundTrip;
    QVERIFY2(updates::parseUpdateJobObject(updates::updateJobToJson(job), &roundTrip, &error),
             qPrintable(error));
    QCOMPARE(roundTrip.packagePath, job.packagePath);
    QCOMPARE(roundTrip.targetVersion, job.targetVersion);
    QCOMPARE(roundTrip.helperWorkDir, job.helperWorkDir);
    QCOMPARE(roundTrip.relaunch, false);
    QCOMPARE(roundTrip.sourceUrl, job.sourceUrl);

    // 可选字段省略时按默认处理。
    QJsonObject noOptional = updates::updateJobToJson(job);
    noOptional.remove(QStringLiteral("sourceUrl"));
    noOptional.remove(QStringLiteral("relaunch"));
    QVERIFY(updates::parseUpdateJobObject(noOptional, &roundTrip, &error));
    QCOMPARE(roundTrip.relaunch, true);

    QString jobFile;
    QVERIFY2(updates::writeUpdateJobFiles(job, &jobFile, &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(jobFile));
    updates::ActiveJobPointer ptr;
    QVERIFY(updates::readActiveJobPointer(dataDir, &ptr));
    QCOMPARE(ptr.jobId, job.jobId);
    QCOMPARE(ptr.helperWorkDir, job.helperWorkDir);
    QFile jf(jobFile);
    QVERIFY(jf.open(QIODevice::ReadOnly));
    updates::UpdateJob fromDisk;
    QVERIFY(updates::parseUpdateJobJson(jf.readAll(), &fromDisk, &error));
    jf.close();  // Windows 下句柄未关会导致 removeRecursively 删不掉 job.json
    QCOMPARE(fromDisk.jobId, job.jobId);

    // result.json 校验 jobId 匹配，避免误读别次任务结果。
    QVERIFY(updates::writeHelperResultJson(job, true, true, 0, QStringLiteral("done"),
                                           QStringLiteral("测试完成")));
    bool done = false, ok = false;
    QVERIFY(updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &done, &ok, nullptr, nullptr));
    QVERIFY(done && ok);
    QVERIFY(!updates::readHelperResultForJob(job.helperWorkDir, QString(32, QLatin1Char('a')),
                                             &done, &ok, nullptr, nullptr));

    // active 指针属于其他 job 时，清理本 job 只删自己的目录，不动他人指针。
    updates::UpdateJob other = job;
    other.jobId = QStringLiteral("fedcba9876543210fedcba9876543210");
    other.helperWorkDir = updates::expectedHelperWorkDir(dataDir, other.jobId);
    QVERIFY(updates::writeUpdateJobFiles(other, nullptr, &error));
    updates::removeUpdateJobFiles(job);
    QVERIFY(!QFileInfo::exists(job.helperWorkDir));
    QVERIFY(updates::readActiveJobPointer(dataDir, &ptr));
    QCOMPARE(ptr.jobId, other.jobId);
    updates::removeUpdateJobFiles(other);
    QVERIFY(!QFileInfo::exists(other.helperWorkDir));
    QVERIFY(!QFileInfo::exists(updates::activeJobPointerPath(dataDir)));

    // user-bundle 合法任务可写可读。
    const QByteArray tarPkg = QByteArray("\x1f\x8b", 2) + QByteArray(30, 't');
    writeFileBytes(QDir(dataDir).filePath(QStringLiteral("updates/cache/u.tar.gz")), tarPkg);
    updates::UpdateJob ubJob = makeTestJob(dataDir, QStringLiteral("user-bundle"),
                                           QStringLiteral("u.tar.gz"), tarPkg, 4321);
    QVERIFY(updates::parseUpdateJobObject(updates::updateJobToJson(ubJob), &roundTrip, &error));

    auto expectBad = [&job](const QJsonObject &obj, const char *why) {
        updates::UpdateJob parsed;
        QString err;
        QVERIFY2(!updates::parseUpdateJobObject(obj, &parsed, &err), why);
        QVERIFY2(!err.isEmpty(), why);
    };
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("packagePath"), QDir(dataDir).filePath(QStringLiteral("outside.exe")));
        expectBad(o, "package outside cache");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("packagePath"), QDir(dataDir).filePath(QStringLiteral("updates/cache/sub/pkg.exe")));
        expectBad(o, "package nested subdir");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
#ifdef Q_OS_WIN
        o.insert(QStringLiteral("packagePath"), QStringLiteral("C:/Windows/System32/cmd.exe"));
#else
        o.insert(QStringLiteral("packagePath"), QStringLiteral("/bin/echo.exe"));
#endif
        expectBad(o, "package system binary path");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("packagePath"),
                 QDir(dataDir).filePath(QStringLiteral("updates/cache/pkg.zip")));
        expectBad(o, "package wrong suffix");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("helperWorkDir"), dataDir);
        expectBad(o, "helperWorkDir equals dataDir");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("kind"), QStringLiteral("deb"));
        expectBad(o, "helper never runs deb");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("kind"), QStringLiteral("zip"));
        expectBad(o, "helper never runs zip");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("platform"), QStringLiteral("linux"));
        expectBad(o, "setup platform mismatch");
    }
    for (const QString &badId : QStringList{QStringLiteral("short"), QStringLiteral("../0123456789abcdef012345"),
                                            QString(32, QLatin1Char('A'))}) {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("jobId"), badId);
        expectBad(o, "bad jobId");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("targetVersion"), QStringLiteral("2.0"));
        expectBad(o, "bad version");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("packageSize"), 1.25);
        expectBad(o, "fractional size");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("packageSha256"), QStringLiteral("abc"));
        expectBad(o, "short sha");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("oldPid"), 0);
        expectBad(o, "zero pid");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("lockFilePath"), QDir(job.dataDir).filePath(QStringLiteral("../lock")));
        expectBad(o, "lock outside dataDir");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("relaunch"), QStringLiteral("yes"));
        expectBad(o, "non-bool relaunch");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("waitExitTimeoutMs"), 5);
        expectBad(o, "tiny timeout");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("installTimeoutMs"), 999999999);
        expectBad(o, "huge install timeout");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("installDir"), QStringLiteral("relative/dir"));
        expectBad(o, "relative installDir");
    }
    {
        QJsonObject o = updates::updateJobToJson(job);
        o.insert(QStringLiteral("installDir"), job.installDir + QStringLiteral("\nwrong"));
        expectBad(o, "newline in path");
    }
    // JSON 文本非对象或损坏同样拒绝。
    updates::UpdateJob ignored;
    QVERIFY(!updates::parseUpdateJobJson(QByteArrayLiteral("[1,2]"), &ignored, &error));
    QVERIFY(!updates::parseUpdateJobJson(QByteArrayLiteral("{"), &ignored, &error));
}

void UpdatesTest::processAliveHelper()
{
    QVERIFY(updates::isProcessAlive(static_cast<qint64>(QCoreApplication::applicationPid())));
    QVERIFY(!updates::isProcessAlive(0));
    QVERIFY(!updates::isProcessAlive(-5));

    QProcess child;
#ifdef Q_OS_WIN
    child.start(QStringLiteral("cmd"), {QStringLiteral("/C"), QStringLiteral("exit 0")});
#else
    child.start(QStringLiteral("/bin/true"), QStringList());
#endif
    QVERIFY(child.waitForStarted(5000));
    const qint64 exitedPid = child.processId();  // 必须在退出前取 PID（Qt 退出后会清零 processId）
    QVERIFY(exitedPid > 0);
    QVERIFY(child.waitForFinished(10000));
    QVERIFY(waitFor(5000, [&]() { return !updates::isProcessAlive(exitedPid); }));

    // runChildProcess 正常输出与超时终止进程组。
    updates::ChildRunResult okRun;
    if (updates::currentBuildPlatform() == QStringLiteral("windows"))
        okRun = updates::runChildProcess(QStringLiteral("cmd"),
            {QStringLiteral("/C"), QStringLiteral("echo hello-child")}, QProcessEnvironment::systemEnvironment(),
            QDir::tempPath(), 5000);
    else
        okRun = updates::runChildProcess(QStringLiteral("/bin/echo"),
            {QStringLiteral("hello-child")}, QProcessEnvironment::systemEnvironment(),
            QDir::tempPath(), 5000);
    QVERIFY(okRun.started && !okRun.timedOut && okRun.exitCode == 0);
    QVERIFY(okRun.tailOutput.contains(QStringLiteral("hello-child")));

    QElapsedTimer clock;
    clock.start();
    updates::ChildRunResult timeoutRun;
    if (updates::currentBuildPlatform() == QStringLiteral("windows"))
        timeoutRun = updates::runChildProcess(QStringLiteral("powershell.exe"),
            {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
             QStringLiteral("Start-Sleep -Seconds 5")},
            QProcessEnvironment::systemEnvironment(), QDir::tempPath(), 300);
    else
        timeoutRun = updates::runChildProcess(QStringLiteral("/bin/sleep"),
            {QStringLiteral("8")}, QProcessEnvironment::systemEnvironment(), QDir::tempPath(), 300);
    QVERIFY(timeoutRun.timedOut);
    QVERIFY(clock.elapsed() < 8000);
}

void UpdatesTest::coordinatorHappyPathAndJobFiles()
{
    CoordinatorEnv env;
    env.init(m_dir->path(), updates::PackageKind::UserBundleTar);
    updates::InstallCoordinator coord;
    env.attach(&coord, 8000, 120);
    QSignalSpy stateSpy(&coord, &updates::InstallCoordinator::stateChanged);

    // 先 idle poll 预登记（模拟页面平时每 2s 轮询）。
    int status = 0;
    const QJsonObject idle = pollClient(&coord, QStringLiteral("client-alpha-0001"), &status);
    QCOMPARE(status, 200);
    QCOMPARE(idle.value(QStringLiteral("phase")).toString(), QStringLiteral("idle"));
    QVERIFY(!idle.value(QStringLiteral("active")).toBool());

    const QUrl source(QStringLiteral("http://192.168.1.100:11924/updates/"));
    QString error;
    QVERIFY2(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                updates::PackageKind::UserBundleTar,
                                updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                source, true, &error), qPrintable(error));
    QCOMPARE(coord.phase(), updates::InstallCoordinator::Phase::Saving);
    QVERIFY(!coord.isFrozen());  // saving 阶段不冻结保存写！
    const QString hid = coord.handshakeId();
    QVERIFY(hid.size() == 32);
    QVERIFY(coord.stateJson().value(QStringLiteral("variant")).toString() == QStringLiteral("user-bundle"));
    QVERIFY(coord.stateJson().value(QStringLiteral("packageKind")).toString() == QStringLiteral("user-bundle"));
    // 预登记页在握手开始即成为 participant。
    QVERIFY(coord.stateJson().value(QStringLiteral("participantCount")).toInt() == 1);

    // 保存阶段业务写不被后端冻结（InstallCoordinator 的 frozen 为 false）。
    QJsonObject st = ackClient(&coord, QStringLiteral("client-alpha-0001"), true, &status);
    QCOMPARE(status, 200);
    QCOMPARE(st.value(QStringLiteral("phase")).toString(), QStringLiteral("saving"));
    QCOMPARE(st.value(QStringLiteral("acknowledged")).toBool(), true);
    QCOMPARE(st.value(QStringLiteral("settling")).toBool(), true);
    // 观察窗未结束前绝不启动助手或退出。
    QTest::qWait(40);
    QCOMPARE(env.helperCalls, 0);
    QCOMPARE(env.quitCount, 0);
    QVERIFY(env.events.isEmpty());

    QVERIFY(waitFor(3000, [&]() { return env.quitCount == 1; }));
    // 验证顺序：localSave -> freezeUi -> backup -> verify -> savePending -> launchHelper -> quit
    const QStringList expectedOrder{
        QStringLiteral("localSave"), QStringLiteral("freezeUi"), QStringLiteral("backup"),
        QStringLiteral("verify"), QStringLiteral("prepareJob"), QStringLiteral("savePending"),
        QStringLiteral("launchHelper"), QStringLiteral("quit")};
    QStringList actualOrder;
    for (const QString &e : env.events)
        if (expectedOrder.contains(e)) actualOrder << e;
    QCOMPARE(actualOrder, expectedOrder);
    QCOMPARE(env.unfreezeCount, 0);   // 成功后不解冻，直接冻结退出。
    QVERIFY(coord.isFrozen());  // 保持冻结直到进程退出
    QVERIFY(env.pendingSaved);
    QVERIFY(env.lastJobJsonValid);
    QVERIFY(env.lastJob.relaunch == false);
    QVERIFY(env.lastJob.sourceUrl == source.toString());
    QCOMPARE(env.lastJob.targetVersion, QStringLiteral("2.0.0"));
    QCOMPARE(env.lastJob.jobId, hid);
    // 任务目录已写入 job.json 与 active 指针。
    QVERIFY(QFileInfo::exists(env.lastLaunchFile));
    updates::ActiveJobPointer active;
    QVERIFY(updates::readActiveJobPointer(env.dataDir, &active));
    QCOMPARE(active.jobId, hid);
    QVERIFY(stateSpy.size() >= 3);
    coord.abortForShutdown();
    QVERIFY(!coord.isFrozen());
}

void UpdatesTest::coordinatorDirtyPresenceAndLeave()
{
    // 1) 粘性 dirty:true 不因 presenceWindow 过期被剔除；新 tab ack 不能替代它；
    //    leave {dirty:true} 不移除，显式 leave {dirty:false} 原子清除后可推进。
    CoordinatorEnv env;
    env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
    updates::InstallCoordinator coord;
    env.attach(&coord, 8000, 100);
    coord.setPresenceWindowMs(60);

    int status = 0;
    pollClient(&coord, QStringLiteral("client-dirty-001"), &status, 1);
    QCOMPARE(status, 200);
    pollClient(&coord, QStringLiteral("client-stale-002"), &status, 0);
    QTest::qWait(110);  // 超过 60ms presenceWindow

    QString error;
    QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                               updates::PackageKind::WindowsSetup,
                               updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                               QUrl(QStringLiteral("http://10.0.0.5:8080/")), false, &error));
    // 只有 dirty 的 client-dirty-001 进入初始 participants（已过期的非 dirty 页不进入）。
    QCOMPARE(coord.stateJson().value(QStringLiteral("participantCount")).toInt(), 1);

    // 新 tab 加入并 ack，不能替代未响应的脏页。
    pollClient(&coord, QStringLiteral("client-new-000003"), &status);
    QCOMPARE(coord.stateJson().value(QStringLiteral("participantCount")).toInt(), 2);
    ackClient(&coord, QStringLiteral("client-new-000003"), true, &status);
    QTest::qWait(250);
    QCOMPARE(coord.phase(), updates::InstallCoordinator::Phase::Saving);
    QCOMPARE(env.helperCalls, 0);
    QCOMPARE(env.quitCount, 0);

    // 脏页发 leave {dirty:true} 不离会。
    QJsonObject leaveDirty{{QStringLiteral("clientId"), QStringLiteral("client-dirty-001")},
                           {QStringLiteral("dirty"), true}};
    coord.leave(leaveDirty, &status);
    QCOMPARE(status, 200);
    QCOMPARE(coord.stateJson().value(QStringLiteral("participantCount")).toInt(), 2);

    // 显式干净 leave {dirty:false} 原子清除并允许提交。
    QJsonObject leaveClean{{QStringLiteral("clientId"), QStringLiteral("client-dirty-001")},
                           {QStringLiteral("dirty"), false}};
    const QJsonObject afterLeave = coord.leave(leaveClean, &status);
    QCOMPARE(status, 200);
    QCOMPARE(afterLeave.value(QStringLiteral("participantCount")).toInt(), 1);
    QVERIFY(waitFor(3000, [&]() { return env.quitCount == 1; }));
    QCOMPARE(env.helperCalls, 1);
    coord.abortForShutdown();

    // 2) 已 ack 页若再次上报 dirty:true 则撤销其确认；leave 幂等。
    {
        CoordinatorEnv env2;
        env2.init(m_dir->path() + QStringLiteral("/second"), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord2;
        env2.attach(&coord2, 8000, 100);
        QVERIFY(coord2.beginInstall(env2.packagePath, env2.artifact(), QStringLiteral("2.0.0"),
                                    updates::PackageKind::WindowsSetup,
                                    updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                    QUrl(QStringLiteral("https://updates.example.test/")), false, &error));
        pollClient(&coord2, QStringLiteral("client-two-00001"));
        const QJsonObject afterAck = ackClient(&coord2, QStringLiteral("client-two-00001"));
        QVERIFY(afterAck.value(QStringLiteral("acknowledged")).toBool());
        const QJsonObject afterDirtyPoll = pollClient(&coord2, QStringLiteral("client-two-00001"), nullptr, 1);
        QVERIFY(!afterDirtyPoll.value(QStringLiteral("acknowledged")).toBool());
        QTest::qWait(200);
        QCOMPARE(env2.quitCount, 0);  // 撤销确认后不能提交

        // 幂等 leave：干净页 leave 两次第二次也 200。
        int st1 = 0, st2 = 0;
        QJsonObject lv{{QStringLiteral("clientId"), QStringLiteral("client-two-00001")},
                       {QStringLiteral("dirty"), false}};
        coord2.leave(lv, &st1);
        const QJsonObject secondLeave = coord2.leave(lv, &st2);
        QCOMPARE(st1, 200);
        QCOMPARE(st2, 200);
        // participants 已被干净 leave 移除 -> participantCount 0，仍需有人确认，不会空集自动提交。
        QCOMPARE(secondLeave.value(QStringLiteral("participantCount")).toInt(), 0);
        QTest::qWait(150);
        QCOMPARE(env2.quitCount, 0);
        // 未知 client 的 clean leave 也是幂等 200。
        QJsonObject lvOther{{QStringLiteral("clientId"), QStringLiteral("client-never-seen")},
                            {QStringLiteral("dirty"), false}};
        coord2.leave(lvOther, &st1);
        QCOMPARE(st1, 200);
        coord2.abortForShutdown();
    }
}

void UpdatesTest::coordinatorQuietWindowCapturesNewTabs()
{
    CoordinatorEnv env;
    env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
    updates::InstallCoordinator coord;
    env.attach(&coord, 8000, 250);  // 250ms 观察窗

    QString error;
    QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                               updates::PackageKind::WindowsSetup,
                               updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                               QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
    pollClient(&coord, QStringLiteral("client-first-0001"));
    ackClient(&coord, QStringLiteral("client-first-0001"));
    QVERIFY(coord.stateJson().value(QStringLiteral("settling")).toBool());

    // 观察窗内新开页 poll 加入：重置观察窗，必须等它也 ack。
    QTest::qWait(100);
    const QJsonObject newTab = pollClient(&coord, QStringLiteral("client-second-002"));
    QCOMPARE(newTab.value(QStringLiteral("participantCount")).toInt(), 2);
    QVERIFY(!newTab.value(QStringLiteral("acknowledged")).toBool());
    // 距第一次 ack 已超过 250ms，但第二页还没 ack：绝不能提交。
    QTest::qWait(200);
    QCOMPARE(coord.phase(), updates::InstallCoordinator::Phase::Saving);
    QCOMPARE(env.quitCount, 0);
    // 第一页已经 ack 过且 dirty 未变，不需要重 ack；第二页 ack 后触发观察窗并提交。
    ackClient(&coord, QStringLiteral("client-second-002"));
    QVERIFY(waitFor(3000, [&]() { return env.quitCount == 1; }));

    // 3) 已确认页在安静观察窗内持续周期 poll（模拟真实前端 400ms 轮询）不得重置观察窗，
    //    否则 1500ms 观察窗会被 400ms 轮询无限推迟直至 30s 超时失败。
    {
        CoordinatorEnv env2;
        env2.init(m_dir->path() + QStringLiteral("/poll-repeat"),
                  updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord2;
        env2.attach(&coord2, 5000, 250);
        QString err;
        QVERIFY(coord2.beginInstall(env2.packagePath, env2.artifact(), QStringLiteral("2.0.0"),
                                    updates::PackageKind::WindowsSetup,
                                    updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                    QUrl(QStringLiteral("http://192.168.1.8/")), false, &err));
        pollClient(&coord2, QStringLiteral("client-repoll-001"));
        ackClient(&coord2, QStringLiteral("client-repoll-001"));
        QVERIFY(coord2.stateJson().value(QStringLiteral("settling")).toBool());
        // 每 40ms 轮询一次并持续超过 250ms 观察窗：提交必须照常完成。
        for (int i = 0; i < 10; ++i) {
            QTest::qWait(40);
            pollClient(&coord2, QStringLiteral("client-repoll-001"));
        }
        QCOMPARE(coord2.phase(), updates::InstallCoordinator::Phase::Committing);
        QCOMPARE(env2.quitCount, 1);
        QVERIFY(env2.events.contains(QStringLiteral("launchHelper")));
    }
}

void UpdatesTest::coordinatorTimeoutAndSaveFailure()
{
    // 1) 超时主动失败：即使没有任何后续 poll，定时器也会把状态置 failed，且不退出、不写盘交接。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord;
        env.attach(&coord, 300, 50);
        QSignalSpy failSpy(&coord, &updates::InstallCoordinator::failed);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
        pollClient(&coord, QStringLiteral("client-slow-00001"));
        QVERIFY(waitFor(2000, [&]() { return coord.phase() == updates::InstallCoordinator::Phase::Failed; }));
        QCOMPARE(failSpy.size(), 1);
        QVERIFY(failSpy.first().at(0).toString().contains(QStringLiteral("超时")));
        QVERIFY(!coord.isFrozen());
        QVERIFY(!coord.stateJson().value(QStringLiteral("active")).toBool());
        QVERIFY(!coord.stateJson().value(QStringLiteral("freezeWrites")).toBool());
        QVERIFY(env.localSaveOk);  // 业务对象未受影响，回调也没进 localSave
        QVERIFY(!env.events.contains(QStringLiteral("localSave")));
        QCOMPARE(env.quitCount, 0);
        // 失败后状态可安全开启新会话。
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
        coord.abortForShutdown();
    }
    // 2) 页面主动报告保存失败 -> 立即 failed（含页面原因），不超时干等。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord;
        env.attach(&coord, 10000, 50);
        QSignalSpy failSpy(&coord, &updates::InstallCoordinator::failed);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
        const QString hid = coord.handshakeId();
        pollClient(&coord, QStringLiteral("client-fail-00001"));
        int status = 0;
        QElapsedTimer clock;
        clock.start();
        const QJsonObject st = ackClient(&coord, QStringLiteral("client-fail-00001"), false, &status,
                                         QStringLiteral("附件上传失败"));
        QCOMPARE(status, 200);
        QVERIFY(clock.elapsed() < 2000);
        QCOMPARE(st.value(QStringLiteral("phase")).toString(), QStringLiteral("failed"));
        QVERIFY(st.value(QStringLiteral("message")).toString().contains(QStringLiteral("附件上传失败")));
        QCOMPARE(failSpy.size(), 1);
        QVERIFY(!coord.isFrozen());
        QCOMPARE(env.quitCount, 0);

        // 失败后迟到的 ack 一律 409，不能触发任何保存/安装。
        ackClient(&coord, QStringLiteral("client-fail-00001"), true, &status);
        QCOMPARE(status, 409);
        // 使用旧 handshakeId 的 cancel 也 409。
        QJsonObject cBody{{QStringLiteral("handshakeId"), hid}};
        coord.cancel(cBody, &status);
        QCOMPARE(status, 409);
        coord.abortForShutdown();
    }
}

void UpdatesTest::coordinatorStaleAckAndInputValidation()
{
    CoordinatorEnv env;
    env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
    updates::InstallCoordinator coord;
    env.attach(&coord, 8000, 50);
    QString error;
    QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                               updates::PackageKind::WindowsSetup,
                               updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                               QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
    const QString hid1 = coord.handshakeId();
    int status = 0;

    // cancel 校验 handShakeId 必须匹配当前会话。
    QJsonObject badCancel{{QStringLiteral("handshakeId"), QStringLiteral("wrong")}};
    coord.cancel(badCancel, &status);
    QCOMPARE(status, 409);
    QJsonObject goodCancel{{QStringLiteral("handshakeId"), hid1}};
    coord.cancel(goodCancel, &status);
    QCOMPARE(status, 200);
    QCOMPARE(coord.phase(), updates::InstallCoordinator::Phase::Idle);
    QVERIFY(!coord.stateJson().value(QStringLiteral("active")).toBool());

    // 开启第二次握手，第一次的迟到 ack 绝不能生效。
    QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                               updates::PackageKind::WindowsSetup,
                               updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                               QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
    QJsonObject staleAck{{QStringLiteral("clientId"), QStringLiteral("client-stale-001")},
                         {QStringLiteral("handshakeId"), hid1},
                         {QStringLiteral("ok"), true}};
    coord.ack(staleAck, &status);
    QCOMPARE(status, 409);
    QCOMPARE(env.quitCount, 0);
    QVERIFY(env.events.isEmpty());

    // 输入校验：非法 clientId / 非 bool dirty / ack 缺字段 / leave 缺 dirty / 未知客户端。
    pollClient(&coord, QStringLiteral("bad id"), &status);
    QCOMPARE(status, 400);
    pollClient(&coord, QStringLiteral("x"), &status);
    QCOMPARE(status, 400);
    pollClient(&coord, QStringLiteral("client-valid-0001"), &status, 1);
    QCOMPARE(status, 200);
    QJsonObject badDirty{{QStringLiteral("clientId"), QStringLiteral("client-valid-0001")},
                         {QStringLiteral("dirty"), QStringLiteral("yes")}};
    coord.poll(badDirty, &status);
    QCOMPARE(status, 400);
    QJsonObject badAck{{QStringLiteral("clientId"), QStringLiteral("client-valid-0001")},
                       {QStringLiteral("handshakeId"), coord.handshakeId()},
                       {QStringLiteral("ok"), QStringLiteral("true")}};
    coord.ack(badAck, &status);
    QCOMPARE(status, 400);
    QJsonObject leaveNoDirty{{QStringLiteral("clientId"), QStringLiteral("client-valid-0001")}};
    coord.leave(leaveNoDirty, &status);
    QCOMPARE(status, 400);
    coord.abortForShutdown();
}

void UpdatesTest::coordinatorStageFailuresUnfreezeAndClean()
{
    struct CaseSpec {
        const char *name;
        int failStage;  // 1 localSave, 2 backup, 3 verify, 4 pendingWrite, 5 launchHelper
    };
    const QList<CaseSpec> cases = {
        {"localSave", 1}, {"backup", 2}, {"verify", 3}, {"pendingWrite", 4}, {"launchHelper", 5}
    };
    int index = 0;
    for (const CaseSpec &spec : cases) {
        ++index;
        QScopedPointer<QTemporaryDir> sub(new QTemporaryDir());
        QVERIFY(sub->isValid());
        CoordinatorEnv env;
        env.init(sub->path(), updates::PackageKind::WindowsSetup);
        if (spec.failStage == 1) env.localSaveOk = false;
        if (spec.failStage == 2) env.backupOk = false;
        if (spec.failStage == 3) env.verifyOk = false;
        if (spec.failStage == 4) env.pendingWriteOk = false;
        if (spec.failStage == 5) env.helperLaunchOk = false;

        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 60);
        QSignalSpy failSpy(&coord, &updates::InstallCoordinator::failed);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), false, &error));
        const QString hid = coord.handshakeId();
        const QString jobDir = updates::expectedHelperWorkDir(env.dataDir, hid);
        pollClient(&coord, QStringLiteral("client-stage-0001"));
        ackClient(&coord, QStringLiteral("client-stage-0001"));
        QVERIFY2(waitFor(4000, [&]() { return coord.phase() == updates::InstallCoordinator::Phase::Failed; }),
                 spec.name);

        // 任何阶段失败：不退出、不残留 pending、job 目录与 active 指针清理、写入解冻。
        QCOMPARE(env.quitCount, 0);
        QVERIFY(!env.pendingSaved);
        QVERIFY(!coord.isFrozen());
        QVERIFY(!coord.isActive());
        QVERIFY(!QFileInfo::exists(jobDir));
        QVERIFY(!QFileInfo::exists(updates::activeJobPointerPath(env.dataDir)));
        QCOMPARE(failSpy.size(), 1);
        QVERIFY(!failSpy.first().at(0).toString().isEmpty());
        if (spec.failStage >= 2) {
            QCOMPARE(env.unfreezeCount, 1);  // freezeUi 之后失败必须 unfreezeUi 恢复提醒与便签
            QVERIFY(env.events.indexOf(QStringLiteral("freezeUi"))
                    < env.events.indexOf(QStringLiteral("unfreezeUi")));
        } else {
            QCOMPARE(env.unfreezeCount, 0);  // localSave 在 freezeUi 之前，失败未冻 UI
        }
        if (spec.failStage == 3) QVERIFY(!env.events.contains(QStringLiteral("savePending")));
        if (spec.failStage == 4 || spec.failStage == 5) {
            QVERIFY(env.events.contains(QStringLiteral("clearPending")));
        }
        coord.abortForShutdown();
    }
}

void UpdatesTest::coordinatorManualModesAndZip()
{
    // 1) 普通内网 HTTP 下 Windows Setup 仍走自动助手（用户取消 HTTPS 硬门槛后的明确行为）。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 60);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.20.30:11924/updates/")), false, &error));
        QCOMPARE(coord.effectiveMode(), updates::InstallCoordinator::HandoffMode::StandaloneHelper);
        pollClient(&coord, QStringLiteral("client-http-00001"));
        ackClient(&coord, QStringLiteral("client-http-00001"));
        QVERIFY(waitFor(3000, [&]() { return env.quitCount == 1; }));
        QCOMPARE(env.helperCalls, 1);
        QCOMPARE(env.externalCalls, 0);
        coord.abortForShutdown();
    }
    // 2) deb 走系统图形 deb 安装器（ExternalDeb -> launchExternal），交接成功后退出。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::Deb);
        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 60);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::Deb,
                                   updates::InstallCoordinator::HandoffMode::ExternalDeb,
                                   QUrl(QStringLiteral("http://192.168.20.30:11924/updates/")), false, &error));
        pollClient(&coord, QStringLiteral("client-deb-000001"));
        ackClient(&coord, QStringLiteral("client-deb-000001"));
        QVERIFY(waitFor(3000, [&]() { return env.quitCount == 1; }));
        QCOMPARE(env.helperCalls, 0);
        QCOMPARE(env.externalCalls, 1);
        QCOMPARE(env.lastExternalMode, updates::InstallCoordinator::HandoffMode::ExternalDeb);
        coord.abortForShutdown();
    }
    // 3) deb 外部安装器打开失败：绝不退出，清 pending，解冻。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::Deb);
        env.externalLaunchOk = false;
        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 60);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::Deb,
                                   updates::InstallCoordinator::HandoffMode::ExternalDeb,
                                   QUrl(QStringLiteral("http://192.168.20.30:11924/updates/")), false, &error));
        pollClient(&coord, QStringLiteral("client-deb-000002"));
        ackClient(&coord, QStringLiteral("client-deb-000002"));
        QVERIFY(waitFor(3000, [&]() { return coord.phase() == updates::InstallCoordinator::Phase::Failed; }));
        QCOMPARE(env.quitCount, 0);
        QVERIFY(!coord.isFrozen());
        QVERIFY(!env.pendingSaved);
        coord.abortForShutdown();
    }
    // 4) portable zip（ManualReveal）：严格验包+备份+PendingInstall 后展示目录，不自动执行、不退出。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsZip);
        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 60);
        QSignalSpy manualSpy(&coord, &updates::InstallCoordinator::manualInstallReady);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsZip,
                                   updates::InstallCoordinator::HandoffMode::ManualReveal,
                                   QUrl(QStringLiteral("http://192.168.20.30:11924/updates/")), false, &error));
        pollClient(&coord, QStringLiteral("client-zip-000001"));
        ackClient(&coord, QStringLiteral("client-zip-000001"));
        QVERIFY(waitFor(3000, [&]() { return manualSpy.size() == 1; }));
        QCOMPARE(coord.phase(), updates::InstallCoordinator::Phase::Idle);
        QVERIFY(!coord.isActive() && !coord.isFrozen());
        QCOMPARE(env.quitCount, 0);
        QCOMPARE(env.helperCalls, 0);
        QCOMPARE(env.externalCalls, 1);
        QCOMPARE(env.lastExternalMode, updates::InstallCoordinator::HandoffMode::ManualReveal);
        QVERIFY(env.pendingSaved);  // 保留 pending 供用户手动覆盖后下次启动核对版本
        QCOMPARE(env.unfreezeCount, 1);
        QVERIFY(manualSpy.first().at(0).toString().contains(QStringLiteral("手动")));
        coord.abortForShutdown();
    }
}

void UpdatesTest::coordinatorBrowserFallbackOnlyWhenNoPages()
{
    // 1) 已有已知活跃页：不调用 openBrowser 盲开新 tab。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord;
        env.attach(&coord, 8000, 80);
        coord.setBrowserFallbackDelayMs(60);
        pollClient(&coord, QStringLiteral("client-open-00001"));
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), true, &error));
        QTest::qWait(200);
        QCOMPARE(env.browserOpens, 0);
        coord.abortForShutdown();
    }
    // 2) 完全没有已知页面且等了兜底延时仍无页面：调用一次 openBrowser，仍等 ack，超时才阻止。
    {
        CoordinatorEnv env;
        env.init(m_dir->path(), updates::PackageKind::WindowsSetup);
        updates::InstallCoordinator coord;
        env.attach(&coord, 700, 60);
        coord.setBrowserFallbackDelayMs(50);
        QString error;
        QVERIFY(coord.beginInstall(env.packagePath, env.artifact(), QStringLiteral("2.0.0"),
                                   updates::PackageKind::WindowsSetup,
                                   updates::InstallCoordinator::HandoffMode::StandaloneHelper,
                                   QUrl(QStringLiteral("http://192.168.1.8/")), true, &error));
        QVERIFY(waitFor(500, [&]() { return env.browserOpens >= 1; }));
        QTest::qWait(120);
        QCOMPARE(env.browserOpens, 1);  // 只兜底打开一次，不反复弹浏览器
        QVERIFY(waitFor(2000, [&]() { return coord.phase() == updates::InstallCoordinator::Phase::Failed; }));
        QCOMPARE(env.quitCount, 0);
        coord.abortForShutdown();
    }
}

void UpdatesTest::realHelperWaitsForLockAndRunsFakeInstaller()
{
    const QByteArray pkg = QByteArray("MZ", 2) + QByteArray(64, 'p');
    const QString pkgFileName = QStringLiteral("setup-helper-test.exe");
    writeFileBytes(QDir(m_dir->path()).filePath(QStringLiteral("data/updates/cache/") + pkgFileName), pkg);
    const QString dataDir = QDir::cleanPath(m_dir->path() + QStringLiteral("/data"));
    updates::UpdateJob job = makeTestJob(dataDir, QStringLiteral("setup"), pkgFileName, pkg,
                                         999999);  // oldPid 用一个极大概率不存在的 PID（先检查）

    QProcess exitedProc;
#ifdef Q_OS_WIN
    exitedProc.start(QStringLiteral("cmd"), {QStringLiteral("/C"), QStringLiteral("exit 0")});
#else
    exitedProc.start(QStringLiteral("/bin/true"), QStringList());
#endif
    QVERIFY(exitedProc.waitForStarted(5000));
    const qint64 capturedPid = exitedProc.processId();
    QVERIFY(capturedPid > 0);
    QVERIFY(exitedProc.waitForFinished(10000));
    const qint64 oldPid = capturedPid;
    QVERIFY(waitFor(5000, [&]() { return !updates::isProcessAlive(oldPid); }));
    job.oldPid = oldPid;
    job.waitExitTimeoutMs = 10000;

    // 测试进程先持有单实例锁，助手必须等锁释放后才执行安装。
    QLockFile heldLock(job.lockFilePath);
    heldLock.setStaleLockTime(30000);
    QVERIFY(heldLock.tryLock(0));

    const QString script = createFakeInstallerScript(m_dir->path(), 0, true);
    const QString marker = fakeMarkerPath(script);
    qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", script.toUtf8());

    QString jobFile, error;
    QVERIFY2(updates::writeUpdateJobFiles(job, &jobFile, &error), qPrintable(error));
    QVERIFY2(updates::launchStandaloneHelper(job, jobFile, &error), qPrintable(error));

    QTest::qWait(600);
    // 锁仍被本测试持有：假安装器还没运行，result 仍是未完成。
    QVERIFY(!QFileInfo::exists(marker));
    bool done = true;
    QVERIFY(updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &done, nullptr, nullptr, nullptr));
    QVERIFY(!done);

    heldLock.unlock();
    int exitCode = -1;
    QString message;
    const bool finished = waitFor(15000, [&]() {
        bool d = false, ok = false;
        return updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &d, &ok, &exitCode, &message)
            && d;
    });
    QVERIFY2(finished, qPrintable(QStringLiteral("helper did not publish a terminal result (installer ran: %1; last result: %2)")
                                     .arg(QFileInfo::exists(marker)).arg(message)));
    QVERIFY2(QFileInfo::exists(marker), "fake installer did not run after lock release");
    bool okResult = false;
    QVERIFY(updates::readHelperResultForJob(job.helperWorkDir, job.jobId, nullptr, &okResult, nullptr, nullptr));
    QVERIFY2(okResult, "helper result should be ok");
    QCOMPARE(exitCode, 0);

    // 等助手自身进程退出（job 目录内临时 exe/DLL 句柄释放）后，任务清理应能完全删掉工作目录。
    QVERIFY(waitFor(10000, [&]() {
        updates::removeUpdateJobFiles(job);
        return !QFileInfo::exists(job.helperWorkDir);
    }));
    QVERIFY(!QFileInfo::exists(updates::activeJobPointerPath(job.dataDir)));
}

void UpdatesTest::realHelperTimesOutWhenOldProcessAlive()
{
    const QByteArray pkg = QByteArray("MZ", 2) + QByteArray(32, 'q');
    const QString pkgFileName = QStringLiteral("setup-timeout-test.exe");
    writeFileBytes(QDir(m_dir->path()).filePath(QStringLiteral("data/updates/cache/") + pkgFileName), pkg);
    const QString dataDir = QDir::cleanPath(m_dir->path() + QStringLiteral("/data"));
    // 旧进程 PID 用当前测试进程（一定存活）：助手必须等到超时且不执行安装器。
    updates::UpdateJob job = makeTestJob(dataDir, QStringLiteral("setup"), pkgFileName, pkg,
                                         static_cast<qint64>(QCoreApplication::applicationPid()));
    job.waitExitTimeoutMs = 600;

    const QString script = createFakeInstallerScript(m_dir->path(), 0, true);
    qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", script.toUtf8());

    QString jobFile, error;
    QVERIFY(updates::writeUpdateJobFiles(job, &jobFile, &error));
    QVERIFY2(updates::launchStandaloneHelper(job, jobFile, &error), qPrintable(error));
    QVERIFY(waitFor(10000, [&]() {
        bool d = false;
        return updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &d, nullptr, nullptr, nullptr) && d;
    }));
    bool ok = true;
    QString message;
    QVERIFY(updates::readHelperResultForJob(job.helperWorkDir, job.jobId, nullptr, &ok, nullptr, &message));
    QVERIFY(!ok);
    QVERIFY(message.contains(QStringLiteral("超时")));
    QVERIFY(!QFileInfo::exists(fakeMarkerPath(script)));
    // 助手已失败退出，锁未被残留持有。
    QVERIFY(waitFor(8000, [&]() {
        QLockFile probe(job.lockFilePath);
        probe.setStaleLockTime(30000);
        if (!probe.tryLock(0)) return false;
        probe.unlock();
        updates::removeUpdateJobFiles(job);
        return !QFileInfo::exists(job.helperWorkDir);
    }));
}

void UpdatesTest::realHelperReportsFakeInstallerFailure()
{
    const QByteArray pkg = QByteArray("MZ", 2) + QByteArray(32, 'r');
    const QString pkgFileName = QStringLiteral("setup-fail-test.exe");
    writeFileBytes(QDir(m_dir->path()).filePath(QStringLiteral("data/updates/cache/") + pkgFileName), pkg);
    const QString dataDir = QDir::cleanPath(m_dir->path() + QStringLiteral("/data"));

    QProcess exitedProc;
#ifdef Q_OS_WIN
    exitedProc.start(QStringLiteral("cmd"), {QStringLiteral("/C"), QStringLiteral("exit 0")});
#else
    exitedProc.start(QStringLiteral("/bin/true"), QStringList());
#endif
    QVERIFY(exitedProc.waitForStarted(5000));
    const qint64 capturedPid = exitedProc.processId();
    QVERIFY(capturedPid > 0);
    QVERIFY(exitedProc.waitForFinished(10000));
    const qint64 deadPid = capturedPid;
    QVERIFY(waitFor(5000, [&]() { return !updates::isProcessAlive(deadPid); }));

    updates::UpdateJob job = makeTestJob(dataDir, QStringLiteral("setup"), pkgFileName, pkg, deadPid);
    const QString script = createFakeInstallerScript(m_dir->path(), 9, false);
    qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", script.toUtf8());

    QString jobFile, error;
    QVERIFY(updates::writeUpdateJobFiles(job, &jobFile, &error));
    QVERIFY(updates::launchStandaloneHelper(job, jobFile, &error));
    QVERIFY(waitFor(10000, [&]() {
        bool d = false;
        return updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &d, nullptr, nullptr, nullptr) && d;
    }));
    bool ok = true;
    int code = 0;
    QString message;
    QVERIFY(updates::readHelperResultForJob(job.helperWorkDir, job.jobId, nullptr, &ok, &code, &message));
    QVERIFY(!ok);
    QCOMPARE(code, 9);
    QVERIFY(message.contains(QStringLiteral("9")) || !message.isEmpty());

    // 同样确认锁最终可用、工作目录可清理。
    QVERIFY(waitFor(8000, [&]() {
        QLockFile probe(job.lockFilePath);
        probe.setStaleLockTime(30000);
        if (!probe.tryLock(0)) return false;
        probe.unlock();
        updates::removeUpdateJobFiles(job);
        return !QFileInfo::exists(job.helperWorkDir);
    }));
}

void UpdatesTest::realHelperHoldsSingleInstanceLockDuringInstall()
{
    const QByteArray pkg = QByteArray("MZ", 2) + QByteArray(32, 'k');
    const QString pkgFileName = QStringLiteral("setup-hold-lock-test.exe");
    writeFileBytes(QDir(m_dir->path()).filePath(QStringLiteral("data/updates/cache/") + pkgFileName), pkg);
    const QString dataDir = QDir::cleanPath(m_dir->path() + QStringLiteral("/data"));

    QProcess exitedProc;
#ifdef Q_OS_WIN
    exitedProc.start(QStringLiteral("cmd"), {QStringLiteral("/C"), QStringLiteral("exit 0")});
#else
    exitedProc.start(QStringLiteral("/bin/true"), QStringList());
#endif
    QVERIFY(exitedProc.waitForStarted(5000));
    const qint64 capturedPid = exitedProc.processId();
    QVERIFY(capturedPid > 0);
    QVERIFY(exitedProc.waitForFinished(10000));
    const qint64 deadPid = capturedPid;
    QVERIFY(waitFor(5000, [&]() { return !updates::isProcessAlive(deadPid); }));

    updates::UpdateJob job = makeTestJob(dataDir, QStringLiteral("setup"), pkgFileName, pkg, deadPid);
    const QString script = createFakeInstallerScript(m_dir->path(), 0, true, true);
    QVERIFY(QFileInfo(script).isFile());
    const QString marker = fakeMarkerPath(script);
    const QDir fixtureDir(QFileInfo(script).absolutePath());
    const QString readyPath = fixtureDir.filePath(QStringLiteral("fake-ready.txt"));
    const QString releasePath = fixtureDir.filePath(QStringLiteral("fake-release.txt"));
    qputenv("KYLINMEMO_UPDATE_FAKE_INSTALLER", script.toUtf8());

    QString jobFile, error;
    QVERIFY2(updates::writeUpdateJobFiles(job, &jobFile, &error), qPrintable(error));
    QVERIFY2(updates::launchStandaloneHelper(job, jobFile, &error), qPrintable(error));

    // 先等脚本进入安装阶段，期间测试不能抢锁；脚本会等 release 才退出。
    waitFor(10000, [&]() {
        bool done = false;
        return QFileInfo::exists(readyPath)
            || (updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &done, nullptr, nullptr, nullptr)
                && done);
    });
    if (!QFileInfo::exists(readyPath)) {
        QFile result(QDir(job.helperWorkDir).filePath(QStringLiteral("result.json")));
        const QByteArray details = result.open(QIODevice::ReadOnly) ? result.readAll() : QByteArray();
        QFAIL(qPrintable(QStringLiteral("假安装器未进入安装阶段：%1").arg(QString::fromUtf8(details))));
    }

    const bool installerRunning = !QFileInfo::exists(marker);
    QLockFile probe(job.lockFilePath);
    probe.setStaleLockTime(30000);
    const bool acquired = probe.tryLock(0);
    const auto lockError = probe.error();
    if (acquired) probe.unlock();
    // 即使探测失败也先放行，避免留下等待中的假安装器。
    QVERIFY(!writeFileBytes(releasePath, QByteArrayLiteral("release")).isEmpty());
    QVERIFY(installerRunning);
    QVERIFY(!acquired);
    QCOMPARE(lockError, QLockFile::LockFailedError);

    bool ok = false;
    QString message;
    QVERIFY(waitFor(15000, [&]() {
        bool done = false;
        return updates::readHelperResultForJob(job.helperWorkDir, job.jobId, &done, &ok, nullptr, &message)
            && done;
    }));
    QVERIFY2(ok, qPrintable(message));
    QVERIFY(QFileInfo::exists(marker));
    QVERIFY(waitFor(8000, [&]() {
        QLockFile probe(job.lockFilePath);
        probe.setStaleLockTime(30000);
        if (!probe.tryLock(0)) return false;
        probe.unlock();
        updates::removeUpdateJobFiles(job);
        return !QFileInfo::exists(job.helperWorkDir);
    }));
}

QTEST_MAIN(UpdatesTest)
#include "tst_updates.moc"
