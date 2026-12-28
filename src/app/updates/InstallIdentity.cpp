#include "QtCompat.h"
#include "InstallIdentity.h"

#include <QCoreApplication>
#include <QSysInfo>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include "../../Common.h"

namespace kl {
namespace updates {
namespace {

bool variantAllowed(const QString &platform, const QString &variant)
{
    if (platform == QStringLiteral("linux"))
        return variant == QStringLiteral("system-qt") || variant == QStringLiteral("user-bundle");
    if (platform == QStringLiteral("windows"))
        return variant == QStringLiteral("setup") || variant == QStringLiteral("portable");
    return false;
}

} // namespace

bool InstallIdentity::isValid() const
{
    return product == QStringLiteral("kylinmemo")
        && (platform == QStringLiteral("linux") || platform == QStringLiteral("windows"))
        && !version.isEmpty()
        && (arch == QStringLiteral("arm64") || arch == QStringLiteral("amd64"))
        && variantAllowed(platform, variant);
}

bool InstallIdentity::isUserBundle() const
{
    return platform == QStringLiteral("linux") && variant == QStringLiteral("user-bundle");
}

QString InstallIdentity::targetKey() const
{
    return platform + QLatin1Char('-') + arch + QLatin1Char('-') + variant;
}

QString currentBuildPlatform()
{
#ifdef Q_OS_WIN
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}

QString currentBuildArch()
{
    // 包身份使用编译期架构：发布清单里的 arm64 / amd64 是打包目标，
    // 不是运行时 CPU 探测结果。QSysInfo::buildCpuArchitecture() 是编译期常量，
    // 比分散的 Q_PROCESSOR_* 宏更可靠（Qt 5.12 的 ARM64 宏名是 Q_PROCESSOR_ARM_64）。
    const QString build = QSysInfo::buildCpuArchitecture();
    if (build == QStringLiteral("arm64")) return QStringLiteral("arm64");
    if (build == QStringLiteral("x86_64")) return QStringLiteral("amd64");
    return QStringLiteral("unknown");
}

QString currentBuildVariantChoices()
{
    return currentBuildPlatform() == QStringLiteral("windows")
        ? QStringLiteral("setup, portable")
        : QStringLiteral("system-qt, user-bundle");
}

InstallIdentity parseInstallInfoJson(const QByteArray &json, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return InstallIdentity();
    };
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("安装身份文件不是有效的 JSON：%1").arg(parseError.errorString()));
    const QJsonObject object = document.object();
    InstallIdentity identity;
    identity.product = object.value(QStringLiteral("product")).toString().toLower();
    identity.platform = object.value(QStringLiteral("platform")).toString().toLower();
    identity.version = object.value(QStringLiteral("version")).toString().trimmed();
    identity.arch = object.value(QStringLiteral("arch")).toString().toLower();
    identity.variant = object.value(QStringLiteral("variant")).toString().toLower();
    if (identity.product != QStringLiteral("kylinmemo"))
        return fail(QStringLiteral("安装身份产品名不是 kylinmemo"));
    if (identity.platform != currentBuildPlatform())
        return fail(QStringLiteral("安装身份平台 %1 与当前程序 %2 不符")
                        .arg(identity.platform, currentBuildPlatform()));
    if (identity.arch != currentBuildArch())
        return fail(QStringLiteral("安装身份架构 %1 与当前构建 %2 不符")
                        .arg(identity.arch, currentBuildArch()));
    if (!variantAllowed(identity.platform, identity.variant))
        return fail(QStringLiteral("安装身份形式 %1 不受支持（允许：%2）")
                        .arg(identity.variant, currentBuildVariantChoices()));
    const QString buildVersion = QStringLiteral(KYLINMEMO_VERSION);
    if (identity.version != buildVersion)
        return fail(QStringLiteral("安装身份版本 %1 与程序版本 %2 不符")
                        .arg(identity.version, buildVersion));
    if (error) error->clear();
    return identity;
}

InstallIdentity readInstallIdentityForExecutable(const QString &executablePath, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return InstallIdentity();
    };
    QString path = kl::envString("KYLINMEMO_UPDATE_INSTALL_INFO_PATH");
    QString expectedVariant;
#ifdef Q_OS_WIN
    if (path.isEmpty())
        path = QFileInfo(executablePath).absolutePath() + QStringLiteral("/install-info.json");
#else
    // 先解析 current 等稳定入口，锁定正在运行的版本；安装版不接受开发测试覆盖。
    const QString executable = QFileInfo(executablePath).canonicalFilePath();
    if (executable.isEmpty()) return fail(QStringLiteral("无法确定当前程序的安装位置"));
    const QString userBundleSuffix = QStringLiteral("/lib/kylinmemo/kylinmemo");
    const QString binSuffix = QStringLiteral("/bin/kylinmemo");
    const bool userBundle = executable.endsWith(userBundleSuffix);
    if (userBundle || executable.endsWith(binSuffix)) {
        const int suffixSize = userBundle ? userBundleSuffix.size() : binSuffix.size();
        const QString prefix = executable.left(executable.size() - suffixSize);
        const bool system = prefix == QStringLiteral("/usr") || prefix == QStringLiteral("/usr/local");
        if (system && !userBundle)
            expectedVariant = QStringLiteral("system-qt");
        else if (userBundle && !system)
            expectedVariant = QStringLiteral("user-bundle");
        if (!expectedVariant.isEmpty())
            path = prefix + QStringLiteral("/share/kylinmemo/install-info.json");
    }
#endif
    if (path.isEmpty())
        return fail(QStringLiteral("未找到安装身份文件 install-info.json"
                                   "（开发环境可设置 KYLINMEMO_UPDATE_INSTALL_INFO_PATH 指向测试身份）"));
    const QFileInfo info(path);
    if (!info.isFile()) return fail(QStringLiteral("未找到安装身份文件 %1").arg(path));
    if (!expectedVariant.isEmpty() && info.canonicalFilePath() != path)
        return fail(QStringLiteral("安装身份文件不在当前程序的安装位置：%1").arg(path));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("无法读取安装身份文件 %1").arg(path));
    const InstallIdentity identity = parseInstallInfoJson(file.readAll(), error);
    if (!identity.isValid()) {
        if (error) *error = QStringLiteral("%1：%2").arg(path, *error);
        return identity;
    }
    if (!expectedVariant.isEmpty() && identity.variant != expectedVariant)
        return fail(QStringLiteral("%1：安装身份形式 %2 与安装位置要求的 %3 不符")
                        .arg(path, identity.variant, expectedVariant));
    return identity;
}

InstallIdentity readInstallIdentity(QString *error)
{
    return readInstallIdentityForExecutable(QCoreApplication::applicationFilePath(), error);
}

} // namespace updates
} // namespace kl
