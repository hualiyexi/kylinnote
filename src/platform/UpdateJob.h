#ifndef KYLINLIST_UPDATE_JOB_H
#define KYLINLIST_UPDATE_JOB_H

// 独立安装助手与应用之间共享的纯 QtCore 数据与校验工具（全部 inline，避免静态库链接耦合）。
// 安全原则：助手只执行本头文件固定拼接出的程序与参数，绝不使用 JSON 中任意命令行/额外参数；
// 安装包必须位于 <dataDir>/updates/cache 直接子文件，且重新通过 size/SHA-256/类型魔数校验。

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <cmath>

namespace kl {
namespace updates {

enum class PackageKind {
    Deb,            // Linux system-qt / bundled-qt（.deb）
    UserBundleTar,  // Linux user-bundle（.tar.gz）
    WindowsSetup,   // Windows setup（Inno Setup .exe）
    WindowsZip      // Windows portable（.zip）
};

inline bool packageKindForVariant(const QString &platform, const QString &variant, PackageKind *out)
{
    PackageKind kind;
    if (platform == QStringLiteral("linux")) {
        if (variant == QStringLiteral("system-qt") || variant == QStringLiteral("bundled-qt"))
            kind = PackageKind::Deb;
        else if (variant == QStringLiteral("user-bundle"))
            kind = PackageKind::UserBundleTar;
        else
            return false;
    } else if (platform == QStringLiteral("windows")) {
        if (variant == QStringLiteral("setup"))
            kind = PackageKind::WindowsSetup;
        else if (variant == QStringLiteral("portable"))
            kind = PackageKind::WindowsZip;
        else
            return false;
    } else {
        return false;
    }
    if (out) *out = kind;
    return true;
}

inline QString packageKindName(PackageKind kind)
{
    switch (kind) {
    case PackageKind::Deb: return QStringLiteral("deb");
    case PackageKind::UserBundleTar: return QStringLiteral("user-bundle");
    case PackageKind::WindowsSetup: return QStringLiteral("setup");
    case PackageKind::WindowsZip: return QStringLiteral("zip");
    }
    return QString();
}

inline bool packageKindFromName(const QString &name, PackageKind *out)
{
    PackageKind kind;
    if (name == QStringLiteral("deb")) kind = PackageKind::Deb;
    else if (name == QStringLiteral("user-bundle")) kind = PackageKind::UserBundleTar;
    else if (name == QStringLiteral("setup")) kind = PackageKind::WindowsSetup;
    else if (name == QStringLiteral("zip")) kind = PackageKind::WindowsZip;
    else return false;
    if (out) *out = kind;
    return true;
}

inline QString expectedPackageSuffix(PackageKind kind)
{
    switch (kind) {
    case PackageKind::Deb: return QStringLiteral(".deb");
    case PackageKind::UserBundleTar: return QStringLiteral(".tar.gz");
    case PackageKind::WindowsSetup: return QStringLiteral(".exe");
    case PackageKind::WindowsZip: return QStringLiteral(".zip");
    }
    return QString();
}

inline bool isHex64String(const QString &text)
{
    if (text.size() != 64) return false;
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (!((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f'))) return false;
    }
    return true;
}

inline bool isStrictVersionString(const QString &text)
{
    if (text.isEmpty() || text.trimmed() != text) return false;
    const QStringList parts = text.split(QLatin1Char('.'));
    if (parts.size() != 3) return false;
    for (const QString &part : parts) {
        if (part.isEmpty() || part.size() > 10) return false;
        if (part.size() > 1 && part.startsWith(QLatin1Char('0'))) return false;
        for (const QChar ch : part)
            if (ch < QLatin1Char('0') || ch > QLatin1Char('9')) return false;
        bool ok = false;
        part.toInt(&ok);
        if (!ok) return false;
    }
    return true;
}

inline bool hasForbiddenPathChars(const QString &path)
{
    if (path.isEmpty() || path.size() > 4096 || path.contains(QChar::Null)) return true;
    for (const QChar ch : path) {
        if (ch.unicode() < 32 || ch.unicode() == 127) return true;
    }
    return false;
}

inline bool isCleanAbsolutePath(const QString &path)
{
    return !hasForbiddenPathChars(path) && QDir::isAbsolutePath(path) && QDir::cleanPath(path) == path;
}

inline bool isSamePath(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
#else
    return QDir::cleanPath(a) == QDir::cleanPath(b);
#endif
}

inline bool isChildPathOf(const QString &childDir, const QString &parentDir)
{
    const QString parent = QDir::cleanPath(parentDir);
    const QString child = QDir::cleanPath(childDir);
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    return child.size() > parent.size() && child.startsWith(parent + QLatin1Char('/'), cs);
}

inline bool verifyPackageFile(const QString &filePath, qint64 expectedSize,
                              const QString &expectedSha256, PackageKind kind,
                              QString *error = nullptr)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QFileInfo info(filePath);
    if (filePath.isEmpty() || hasForbiddenPathChars(filePath) || !info.exists()
        || !info.isFile() || info.isSymLink())
        return fail(QStringLiteral("安装包不存在或不是普通文件"));
    if (expectedSize < 0 || info.size() != expectedSize)
        return fail(QStringLiteral("安装包大小与发布清单不符"));
    if (!isHex64String(expectedSha256.toLower()))
        return fail(QStringLiteral("清单中的安装包哈希格式不正确"));
    const QString fileName = info.fileName();
    if (!fileName.endsWith(expectedPackageSuffix(kind), Qt::CaseInsensitive))
        return fail(QStringLiteral("安装包扩展名与安装形式不符"));

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("无法读取安装包进行校验"));
    const QByteArray head = file.read(8);
    bool magicOk = false;
    switch (kind) {
    case PackageKind::Deb:
        magicOk = head == QByteArray("!<arch>\n", 8);
        break;
    case PackageKind::UserBundleTar:
        magicOk = head.size() >= 2
            && static_cast<unsigned char>(head.at(0)) == 0x1f
            && static_cast<unsigned char>(head.at(1)) == 0x8b;
        break;
    case PackageKind::WindowsSetup:
        magicOk = head.startsWith("MZ");
        break;
    case PackageKind::WindowsZip:
        magicOk = head.startsWith(QByteArray("PK\x03\x04", 4));
        break;
    }
    if (!magicOk) {
        file.close();
        return fail(QStringLiteral("安装包文件头格式与类型不符"));
    }
    if (!file.seek(0)) {
        file.close();
        return fail(QStringLiteral("读取安装包失败"));
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        file.close();
        return fail(QStringLiteral("计算安装包校验和失败"));
    }
    file.close();
    const QString actual = QString::fromLatin1(hash.result().toHex());
    if (actual.compare(expectedSha256, Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("安装包 SHA-256 与发布清单不符"));
    if (error) error->clear();
    return true;
}

// 解包前的 tar 成员名纯文本预检：拒绝绝对路径、反斜杠、控制字符、. / .. 片段、重复条目；
// 顶层目录必须精确为 kylinlist_<version>_<arch>_user-bundle，并包含关键文件。
// 解出后还会用 payload.sh 的 regular_tree/check_payload 拦截符号链接、硬链接、特殊权限与哈希差异。
inline bool validateUserBundleTarListing(const QByteArray &listingBytes,
                                         const QString &version, const QString &arch,
                                         QString *error = nullptr)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (listingBytes.isEmpty() || listingBytes.contains('\0') || listingBytes.contains('\r'))
        return fail(QStringLiteral("安装包目录清单为空或含有非法字符"));
    if (listingBytes.size() > 16 * 1024 * 1024)
        return fail(QStringLiteral("安装包目录清单过大"));
    const QString text = QString::fromUtf8(listingBytes);
    if (text.toUtf8() != listingBytes)
        return fail(QStringLiteral("安装包目录清单不是有效 UTF-8"));
    const QString topDir = QStringLiteral("kylinlist_%1_%2_user-bundle").arg(version, arch);
    QList<QByteArray> rawLines = listingBytes.split('\n');
    if (!rawLines.isEmpty() && rawLines.last().isEmpty()) rawLines.removeLast();
    if (rawLines.isEmpty()) return fail(QStringLiteral("安装包内没有任何文件"));

    QSet<QString> seen;
    for (const QByteArray &rawLine : rawLines) {
        if (rawLine.isEmpty()) return fail(QStringLiteral("安装包目录清单含空行"));
        const QString entry = QString::fromUtf8(rawLine);
        for (const QChar ch : entry) {
            const ushort u = ch.unicode();
            if (u < 32 || u == 127)
                return fail(QStringLiteral("安装包内文件名含控制字符"));
        }
        if (entry.contains(QLatin1Char('\\')) || entry.startsWith(QLatin1Char('/')))
            return fail(QStringLiteral("安装包内存在绝对路径或反斜杠路径"));
        const QString clean = entry.endsWith(QLatin1Char('/')) ? entry.chopped(1) : entry;
        if (clean != topDir && !clean.startsWith(topDir + QLatin1Char('/')))
            return fail(QStringLiteral("安装包顶层目录不是预期的 %1").arg(topDir));
        const QStringList segments = clean.split(QLatin1Char('/'));
        for (const QString &segment : segments)
            if (segment.isEmpty() || segment == QStringLiteral(".")
                || segment == QStringLiteral(".."))
                return fail(QStringLiteral("安装包路径包含非法片段"));
        if (seen.contains(clean))
            return fail(QStringLiteral("安装包内路径重复：%1").arg(clean));
        seen.insert(clean);
    }
    static const char *required[] = {
        "bin/kylinlist",
        "lib/kylinlist/kylinlist",
        "lib/kylinlist/kylinlist-updater",
        "bin/kylinlist-setup.sh",
        "bin/payload.sh",
        "qt.conf",
        ".kylinlist-files",
        "share/kylinlist/install-info.json",
        "share/kylinlist/web/index.html"
    };
    for (const char *rel : required) {
        if (!seen.contains(topDir + QLatin1Char('/') + QString::fromLatin1(rel)))
            return fail(QStringLiteral("安装包缺少必要文件：%1").arg(QString::fromLatin1(rel)));
    }
    if (error) error->clear();
    return true;
}

// 给 tar / bash 子进程的干净环境：剔除动态库劫持、插件劫持、TAR_OPTIONS 与测试钩子。
inline QProcessEnvironment cleanUpdaterProcessEnvironment(const QProcessEnvironment &base,
                                                          bool stripDataDir = true)
{
    QProcessEnvironment env = base;
    const char *removeKeys[] = {
        "LD_LIBRARY_PATH", "LD_PRELOAD", "LD_AUDIT",
        "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QT_QPA_PLATFORM",
        "QML2_IMPORT_PATH", "TAR_OPTIONS", "GZIP", "BASH_ENV", "ENV", "CDPATH",
        "KYLINLIST_UPDATE_FAKE_INSTALLER", "KYLINLIST_UPDATE_HELPER_PATH"
    };
    for (const char *key : removeKeys) env.remove(QString::fromLatin1(key));
    if (stripDataDir) {
        env.remove(QStringLiteral("KYLINLIST_DATA_DIR"));
        env.remove(QStringLiteral("KYLINLIST_UPDATE_INSTALL_INFO_PATH"));
    }
    QString path = env.value(QStringLiteral("PATH"));
    if (!path.contains(QStringLiteral("/usr/bin")))
        path = path.isEmpty() ? QStringLiteral("/usr/bin:/bin")
                              : path + QStringLiteral(":/usr/bin:/bin");
    env.insert(QStringLiteral("PATH"), path);
    return env;
}

// 使用绝对路径的 tar 可执行文件，避免 PATH 被污染时调用到同名程序。
inline QString systemTarPath()
{
#ifdef Q_OS_WIN
    const QString systemRoot = qEnvironmentVariable("SystemRoot");
    if (!systemRoot.isEmpty()) {
        const QString candidate = systemRoot + QStringLiteral("/System32/tar.exe");
        if (QFileInfo(candidate).isFile()) return candidate;
    }
    return QStringLiteral("tar.exe");
#else
    const QString candidate = QStringLiteral("/bin/tar");
    if (QFileInfo(candidate).isExecutable()) return candidate;
    return QStringLiteral("/usr/bin/tar");
#endif
}

// 运行 tar -tzf 并用 validateUserBundleTarListing 预检（在调用任何安装逻辑之前完成）。
inline bool checkUserBundleTarArchive(const QString &archivePath, const QString &version,
                                      const QString &arch, int timeoutMs = 120000,
                                      QString *error = nullptr, QByteArray *listingOut = nullptr)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    QProcess tar;
    tar.setProcessChannelMode(QProcess::SeparateChannels);
    QProcessEnvironment env = cleanUpdaterProcessEnvironment(QProcessEnvironment::systemEnvironment());
    QStringList args;
#ifdef Q_OS_LINUX
    // C locale 会把合法中文文件名转义成八进制；仍须转义控制字符，不能破坏逐行校验。
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    args << QStringLiteral("--quoting-style=escape");
#endif
    args << QStringLiteral("-tzf") << archivePath;
    tar.setProcessEnvironment(env);
    tar.setProgram(systemTarPath());
    tar.setArguments(args);
    tar.start(QIODevice::ReadOnly);
    if (!tar.waitForStarted(5000))
        return fail(QStringLiteral("无法启动系统 tar 校验安装包"));
    QByteArray listing;
    qint64 total = 0;
    QElapsedTimer clock;
    clock.start();
    while (true) {
        if (tar.state() != QProcess::NotRunning) tar.waitForReadyRead(100);
        listing.append(tar.readAllStandardOutput());
        total += tar.readAllStandardError().size();  // 排干 stderr 防管道堵塞
        if (listing.size() > 16 * 1024 * 1024 || total > 32 * 1024 * 1024) {
            tar.kill();
            tar.waitForFinished(3000);
            return fail(QStringLiteral("安装包文件条目过多，已拒绝"));
        }
        if (tar.state() == QProcess::NotRunning) break;
        if (clock.elapsed() > timeoutMs) {
            tar.kill();
            tar.waitForFinished(3000);
            return fail(QStringLiteral("读取安装包目录超时，已取消"));
        }
    }
    listing.append(tar.readAllStandardOutput());
    if (tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0)
        return fail(QStringLiteral("安装包不是有效的 gzip tar 或已损坏（tar 退出码 %1）").arg(tar.exitCode()));
    QString listError;
    if (!validateUserBundleTarListing(listing, version, arch, &listError))
        return fail(listError);
    if (listingOut) *listingOut = listing;
    if (error) error->clear();
    return true;
}

// 独立助手任务：只包含结构化字段，助手据此固定拼装程序与参数。
// installDir 含义：
//   kind=user-bundle（Linux）: 用户安装根目录，如 /home/u/.local/opt/kylinlist（含 current/ 与 versions/）
//   kind=setup（Windows）: Inno Setup 目标目录 {app}（含 kylinlist.exe 与 install-info.json）
struct UpdateJob {
    int schemaVersion = 1;
    QString jobId;
    QString kind;            // "user-bundle" 或 "setup"
    QString targetVersion;
    QString platform;        // linux / windows
    QString arch;            // arm64 / amd64
    QString variant;         // user-bundle / setup
    QString packagePath;     // <dataDir>/updates/cache/ 直接子文件
    qint64 packageSize = -1;
    QString packageSha256;
    qint64 oldPid = -1;
    QString dataDir;
    QString lockFilePath;
    QString installDir;
    QString helperWorkDir;   // 必须精确等于 <dataDir>/updates/jobs/<jobId>
    bool relaunch = true;
    int waitExitTimeoutMs = 120000;
    int installTimeoutMs = 600000;
    QString sourceUrl;       // 包来源完整 URL（记录与审计用；内网 HTTP/HTTPS 均可自动交接）
};

inline QString expectedHelperWorkDir(const QString &dataDir, const QString &jobId)
{
    return QDir::cleanPath(QDir(dataDir).absoluteFilePath(
        QStringLiteral("updates/jobs/") + jobId));
}

inline QString helperResultFilePath(const UpdateJob &job)
{
    return QDir(job.helperWorkDir).filePath(QStringLiteral("result.json"));
}

inline QJsonObject updateJobToJson(const UpdateJob &job)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("schemaVersion"), job.schemaVersion);
    obj.insert(QStringLiteral("jobId"), job.jobId);
    obj.insert(QStringLiteral("kind"), job.kind);
    obj.insert(QStringLiteral("targetVersion"), job.targetVersion);
    obj.insert(QStringLiteral("platform"), job.platform);
    obj.insert(QStringLiteral("arch"), job.arch);
    obj.insert(QStringLiteral("variant"), job.variant);
    obj.insert(QStringLiteral("packagePath"), job.packagePath);
    obj.insert(QStringLiteral("packageSize"), static_cast<double>(job.packageSize));
    obj.insert(QStringLiteral("packageSha256"), job.packageSha256);
    obj.insert(QStringLiteral("oldPid"), static_cast<double>(job.oldPid));
    obj.insert(QStringLiteral("dataDir"), job.dataDir);
    obj.insert(QStringLiteral("lockFilePath"), job.lockFilePath);
    obj.insert(QStringLiteral("installDir"), job.installDir);
    obj.insert(QStringLiteral("helperWorkDir"), job.helperWorkDir);
    obj.insert(QStringLiteral("relaunch"), job.relaunch);
    obj.insert(QStringLiteral("waitExitTimeoutMs"), job.waitExitTimeoutMs);
    obj.insert(QStringLiteral("installTimeoutMs"), job.installTimeoutMs);
    obj.insert(QStringLiteral("sourceUrl"), job.sourceUrl);
    return obj;
}

inline bool isHexJobId(const QString &id)
{
    if (id.size() != 32) return false;
    for (const QChar ch : id) {
        const ushort u = ch.unicode();
        if (!((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f'))) return false;
    }
    return true;
}

inline bool parseUpdateJobObject(const QJsonObject &obj, UpdateJob *job, QString *error = nullptr)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (!job) return fail(QStringLiteral("内部参数错误"));
    UpdateJob out;
    const QJsonValue schema = obj.value(QStringLiteral("schemaVersion"));
    if (!schema.isDouble() || schema.toDouble() != 1)
        return fail(QStringLiteral("任务文件 schemaVersion 不支持"));
    out.jobId = obj.value(QStringLiteral("jobId")).toString();
    if (!isHexJobId(out.jobId))
        return fail(QStringLiteral("任务文件 jobId 格式非法"));

    out.kind = obj.value(QStringLiteral("kind")).toString();
    out.platform = obj.value(QStringLiteral("platform")).toString();
    out.variant = obj.value(QStringLiteral("variant")).toString();
    out.arch = obj.value(QStringLiteral("arch")).toString();
    PackageKind kindEnum;
    if (!packageKindFromName(out.kind, &kindEnum)
        || (kindEnum != PackageKind::UserBundleTar && kindEnum != PackageKind::WindowsSetup))
        return fail(QStringLiteral("独立助手不支持此任务类型"));
    if ((kindEnum == PackageKind::UserBundleTar
         && (out.platform != QStringLiteral("linux") || out.variant != QStringLiteral("user-bundle")))
        || (kindEnum == PackageKind::WindowsSetup
            && (out.platform != QStringLiteral("windows") || out.variant != QStringLiteral("setup"))))
        return fail(QStringLiteral("任务平台、安装形式与类型不匹配"));
    if (out.arch != QStringLiteral("arm64") && out.arch != QStringLiteral("amd64"))
        return fail(QStringLiteral("任务架构不受支持"));

    out.targetVersion = obj.value(QStringLiteral("targetVersion")).toString();
    if (!isStrictVersionString(out.targetVersion))
        return fail(QStringLiteral("任务目标版本号非法"));

    out.packagePath = obj.value(QStringLiteral("packagePath")).toString();
    out.dataDir = obj.value(QStringLiteral("dataDir")).toString();
    out.lockFilePath = obj.value(QStringLiteral("lockFilePath")).toString();
    out.installDir = obj.value(QStringLiteral("installDir")).toString();
    out.helperWorkDir = obj.value(QStringLiteral("helperWorkDir")).toString();
    for (const QString *p : {&out.packagePath, &out.dataDir, &out.lockFilePath,
                             &out.installDir, &out.helperWorkDir})
        if (!isCleanAbsolutePath(*p))
            return fail(QStringLiteral("任务路径字段必须是规范绝对路径"));

    // 包路径必须精确位于 <dataDir>/updates/cache 的直接子级，防止助手被执行任意路径程序。
    const QString cacheDir = QDir(out.dataDir).filePath(QStringLiteral("updates/cache"));
    if (!isSamePath(QFileInfo(out.packagePath).absolutePath(), cacheDir)
        || !isChildPathOf(out.packagePath, QDir(out.dataDir).absolutePath()))
        return fail(QStringLiteral("安装包路径不在更新缓存目录内"));
    const QString suffix = expectedPackageSuffix(kindEnum);
    if (!QFileInfo(out.packagePath).fileName().endsWith(suffix, Qt::CaseInsensitive))
        return fail(QStringLiteral("安装包文件名后缀与任务类型不符"));

    if (!isSamePath(out.helperWorkDir, expectedHelperWorkDir(out.dataDir, out.jobId)))
        return fail(QStringLiteral("助手工作目录与 dataDir/jobId 不一致"));
    if (isSamePath(out.lockFilePath, out.dataDir) || !isChildPathOf(out.lockFilePath, out.dataDir))
        return fail(QStringLiteral("单实例锁路径不在数据目录内"));

    const QJsonValue sizeVal = obj.value(QStringLiteral("packageSize"));
    if (!sizeVal.isDouble() || sizeVal.toDouble() < 0 || sizeVal.toDouble() > 9007199254740992.0
        || sizeVal.toDouble() != std::floor(sizeVal.toDouble()))
        return fail(QStringLiteral("任务 packageSize 非法"));
    out.packageSize = static_cast<qint64>(sizeVal.toDouble());

    out.packageSha256 = obj.value(QStringLiteral("packageSha256")).toString();
    if (!isHex64String(out.packageSha256))
        return fail(QStringLiteral("任务 packageSha256 非法"));

    const QJsonValue pidVal = obj.value(QStringLiteral("oldPid"));
    if (!pidVal.isDouble() || pidVal.toDouble() < 1 || pidVal.toDouble() > 2147483647.0
        || pidVal.toDouble() != std::floor(pidVal.toDouble()))
        return fail(QStringLiteral("任务 oldPid 非法"));
    out.oldPid = static_cast<qint64>(pidVal.toDouble());

    if (obj.contains(QStringLiteral("relaunch"))) {
        if (!obj.value(QStringLiteral("relaunch")).isBool())
            return fail(QStringLiteral("任务 relaunch 必须是布尔值"));
        out.relaunch = obj.value(QStringLiteral("relaunch")).toBool();
    }
    const auto intField = [&](const char *key, int defaultValue, int minValue, int maxValue,
                              int *target) -> bool {
        const QJsonValue v = obj.value(QString::fromLatin1(key));
        if (v.isUndefined()) { *target = defaultValue; return true; }
        if (!v.isDouble() || v.toDouble() != std::floor(v.toDouble())
            || v.toDouble() < minValue || v.toDouble() > maxValue)
            return false;
        *target = v.toInt();
        return true;
    };
    if (!intField("waitExitTimeoutMs", 120000, 100, 600000, &out.waitExitTimeoutMs)
        || !intField("installTimeoutMs", 600000, 100, 3600000, &out.installTimeoutMs))
        return fail(QStringLiteral("任务超时参数非法"));

    if (obj.contains(QStringLiteral("sourceUrl"))) {
        if (!obj.value(QStringLiteral("sourceUrl")).isString())
            return fail(QStringLiteral("任务 sourceUrl 必须是字符串"));
        out.sourceUrl = obj.value(QStringLiteral("sourceUrl")).toString();
    }
    if (!out.sourceUrl.isEmpty()) {
        const QUrl source(out.sourceUrl);
        if (!source.isValid() || source.host().isEmpty()
            || (source.scheme() != QStringLiteral("http") && source.scheme() != QStringLiteral("https")))
            return fail(QStringLiteral("任务 sourceUrl 不是有效的 http/https 地址"));
    }
    *job = out;
    if (error) error->clear();
    return true;
}

inline bool parseUpdateJobJson(const QByteArray &bytes, UpdateJob *job, QString *error = nullptr)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("任务文件不是有效 JSON 对象");
        return false;
    }
    return parseUpdateJobObject(doc.object(), job, error);
}

inline bool writeAtomically0600(const QString &path, const QByteArray &bytes, QString *error = nullptr)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = QStringLiteral("无法写入任务状态文件：%1").arg(path);
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return true;
}

inline QString activeJobPointerPath(const QString &dataDir)
{
    return QDir(dataDir).filePath(QStringLiteral("updates/active-job.json"));
}

// 先落 job.json，再原子更新 active-job.json 指针，最后由调用方写 Settings PendingInstall。
inline bool writeUpdateJobFiles(const UpdateJob &job, QString *jobFileOut, QString *error = nullptr)
{
    UpdateJob validated;
    if (!parseUpdateJobObject(updateJobToJson(job), &validated, error))
        return false;
    if (!QDir().mkpath(job.helperWorkDir)) {
        if (error) *error = QStringLiteral("无法创建助手工作目录");
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(job.helperWorkDir,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    const QString jobFile = QDir(job.helperWorkDir).filePath(QStringLiteral("job.json"));
    const QByteArray json = QJsonDocument(updateJobToJson(job)).toJson(QJsonDocument::Compact);
    if (!writeAtomically0600(jobFile, json, error)) return false;

    QJsonObject pointer;
    pointer.insert(QStringLiteral("jobId"), job.jobId);
    pointer.insert(QStringLiteral("jobFile"), jobFile);
    pointer.insert(QStringLiteral("helperWorkDir"), job.helperWorkDir);
    pointer.insert(QStringLiteral("targetVersion"), job.targetVersion);
    pointer.insert(QStringLiteral("updatedAtUtcMs"), static_cast<double>(QDateTime::currentMSecsSinceEpoch()));
    if (!writeAtomically0600(activeJobPointerPath(job.dataDir),
                             QJsonDocument(pointer).toJson(QJsonDocument::Compact), error))
        return false;
    if (jobFileOut) *jobFileOut = jobFile;
    return true;
}

struct ActiveJobPointer {
    QString jobId;
    QString jobFile;
    QString helperWorkDir;
    QString targetVersion;
};

inline bool readActiveJobPointer(const QString &dataDir, ActiveJobPointer *pointer)
{
    QFile file(activeJobPointerPath(dataDir));
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) return false;
    const QJsonObject obj = doc.object();
    ActiveJobPointer out;
    out.jobId = obj.value(QStringLiteral("jobId")).toString();
    out.jobFile = obj.value(QStringLiteral("jobFile")).toString();
    out.helperWorkDir = obj.value(QStringLiteral("helperWorkDir")).toString();
    out.targetVersion = obj.value(QStringLiteral("targetVersion")).toString();
    if (!isHexJobId(out.jobId) || !isStrictVersionString(out.targetVersion)
        || !isCleanAbsolutePath(out.helperWorkDir)
        || !isSamePath(out.helperWorkDir, expectedHelperWorkDir(dataDir, out.jobId))
        || !isCleanAbsolutePath(out.jobFile)
        || !isSamePath(out.jobFile, QDir(out.helperWorkDir).filePath(QStringLiteral("job.json"))))
        return false;
    if (pointer) *pointer = out;
    return true;
}

// 读取助手结果（不抛异常，缺文件/半成品 JSON 返回 false）。验证 jobId 与指针一致。
inline bool readHelperResultForJob(const QString &helperWorkDir, const QString &expectedJobId,
                                   bool *done, bool *ok, int *exitCode, QString *message)
{
    const QString path = QDir(helperWorkDir).filePath(QStringLiteral("result.json"));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.size() > 1024 * 1024) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) return false;
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("jobId")).toString() != expectedJobId) return false;
    const QJsonValue doneVal = obj.value(QStringLiteral("done"));
    const QJsonValue okVal = obj.value(QStringLiteral("ok"));
    if (!doneVal.isBool() || !okVal.isBool()) return false;
    if (done) *done = doneVal.toBool();
    if (ok) *ok = okVal.toBool();
    if (exitCode) *exitCode = obj.value(QStringLiteral("exitCode")).toInt(-1);
    if (message) *message = obj.value(QStringLiteral("message")).toString().left(600);
    return true;
}

// 仅清理确认属于本 job 的文件；绝不跟随符号链接或删除目录外路径。
inline void removeUpdateJobFiles(const UpdateJob &job)
{
    if (!isHexJobId(job.jobId) || !isCleanAbsolutePath(job.dataDir)) return;
    const QString expectedDir = expectedHelperWorkDir(job.dataDir, job.jobId);
    if (!isCleanAbsolutePath(job.helperWorkDir) || !isSamePath(job.helperWorkDir, expectedDir))
        return;
    ActiveJobPointer pointer;
    const QString activePath = activeJobPointerPath(job.dataDir);
    if (readActiveJobPointer(job.dataDir, &pointer) && pointer.jobId == job.jobId) {
        const QFileInfo info(activePath);
        if (!info.isSymLink()) QFile::remove(activePath);
    }
    const QFileInfo dirInfo(job.helperWorkDir);
    if (dirInfo.exists() && dirInfo.isDir() && !dirInfo.isSymLink()) {
        QDir dir(job.helperWorkDir);
        // 目录内 job.json 可能属于当前 job；整个目录名已被限制为本次随机 jobId。
        dir.removeRecursively();
    }
}

} // namespace updates
} // namespace kl

#endif // KYLINLIST_UPDATE_JOB_H
