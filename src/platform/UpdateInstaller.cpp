#include "QtCompat.h"
#include "UpdateInstaller.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include "UpdateJob.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kl {
namespace updates {
namespace {

QString sha256OfFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) return QString();
    return QString::fromLatin1(hash.result().toHex());
}

#ifdef Q_OS_LINUX
// 通过 /usr/bin/env -u 清除继承的 LD_LIBRARY_PATH/Qt 插件环境后再调系统工具，避免污染系统程序。
bool startCleanDetached(const QString &program, const QStringList &args)
{
    static const char *cleanKeys[] = {
        "LD_LIBRARY_PATH", "LD_PRELOAD", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH",
        "QT_QPA_PLATFORM", "QML2_IMPORT_PATH"
    };
    QStringList envArgs;
    for (const char *key : cleanKeys) envArgs << QStringLiteral("-u") << QString::fromLatin1(key);
    QString envProgram = QStringLiteral("/usr/bin/env");
    if (!QFileInfo(envProgram).isExecutable()) envProgram = QStringLiteral("/bin/env");
    const bool envUsable = QFileInfo(envProgram).isExecutable();
    if (!envUsable) {
        // 极简回退：xdg-open 本身通常仍能从 PATH 解析。
        return QProcess::startDetached(program, args, QStringLiteral("/"));
    }
    return QProcess::startDetached(envProgram, envArgs + QStringList{program} + args,
                                   QStringLiteral("/"));
}
#endif

#ifdef Q_OS_WIN
QString loadedQt5CoreDir()
{
    // 从已加载的 Qt5Core.dll 模块取真实目录，避免开发目录缺 qt.conf 导致 QLibraryInfo 前缀失真。
    HMODULE module = GetModuleHandleW(L"Qt5Core.dll");
    if (!module) return QString();
    wchar_t path[MAX_PATH] = {0};
    const DWORD len = GetModuleFileNameW(module, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return QString();
    return QFileInfo(QString::fromWCharArray(path, static_cast<int>(len))).absolutePath();
}
#endif

} // namespace

bool verifyInstallerFile(const QString &filePath, qint64 expectedSize,
                         const QString &expectedSha256, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile() || info.isSymLink())
        return fail(QStringLiteral("找不到已下载的安装包"));
    if (info.size() != expectedSize)
        return fail(QStringLiteral("安装包大小与发布清单不符"));
    const QString actual = sha256OfFile(filePath);
    if (actual.isEmpty())
        return fail(QStringLiteral("无法读取安装包进行校验"));
    if (actual.compare(expectedSha256, Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("安装包校验失败，文件内容与发布清单不符"));
    if (error) error->clear();
    return true;
}

bool handOffToInstaller(const QString &filePath, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile())
        return fail(QStringLiteral("找不到安装包：%1").arg(filePath));

    const QString fakeInstaller = kl::envString("KYLINMEMO_UPDATE_FAKE_INSTALLER");
    if (!fakeInstaller.isEmpty()) {
        // 测试钩子：用指定脚本代替真实系统安装器。脚本以安装包路径作为唯一参数。
#ifdef Q_OS_WIN
        const bool started = QProcess::startDetached(
            QStringLiteral("cmd"), {QStringLiteral("/C"), fakeInstaller, filePath});
#else
        const bool started = QProcess::startDetached(
            QStringLiteral("/bin/sh"), {fakeInstaller, filePath});
#endif
        return started ? true
            : fail(QStringLiteral("无法启动测试安装器：%1").arg(fakeInstaller));
    }

    const QString suffix = info.suffix().toLower();
#ifdef Q_OS_WIN
    if (suffix == QStringLiteral("exe")) {
        // 仅可信来源才允许启动 Inno 安装界面；自动更新走独立助手而非这里。
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(filePath))) return true;
        return fail(QStringLiteral("无法启动安装程序，请手动运行：%1").arg(filePath));
    }
    if (suffix == QStringLiteral("zip")) {
        if (revealPackageInFileManager(filePath, error)) return true;
        return false;
    }
    return fail(QStringLiteral("无法识别的 Windows 安装包类型：.%1").arg(suffix));
#else
    if (suffix == QStringLiteral("deb")) {
        // 交给系统默认的图形化 deb 安装器完成授权、依赖与覆盖安装。
        const QString xdgOpen = QStandardPaths::findExecutable(QStringLiteral("xdg-open"));
        bool ok = false;
        if (!xdgOpen.isEmpty())
            ok = startCleanDetached(xdgOpen, {filePath});
        if (!ok) ok = QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
        if (ok) return true;
        return fail(QStringLiteral("系统没有可用的安装程序打开该 deb，请手动安装：%1").arg(filePath));
    }
    return fail(QStringLiteral("无法识别的 Linux 安装包类型：.%1").arg(suffix));
#endif
}

bool revealPackageInFileManager(const QString &filePath, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile())
        return fail(QStringLiteral("找不到已下载的安装包：%1").arg(filePath));

#ifdef Q_OS_WIN
    // explorer /select, 只选中文件，绝不执行文件本身。
    const QString explorer = QStringLiteral("explorer.exe");
    if (QProcess::startDetached(explorer, {QStringLiteral("/select,")
                                           + QDir::toNativeSeparators(info.absoluteFilePath())}))
        return true;
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath())))
        return true;
    return fail(QStringLiteral("无法打开安装包所在文件夹：%1").arg(info.absolutePath()));
#else
    const QString folder = info.absolutePath();
    const QString xdgOpen = QStandardPaths::findExecutable(QStringLiteral("xdg-open"));
    bool ok = false;
    if (!xdgOpen.isEmpty()) ok = startCleanDetached(xdgOpen, {folder});
    if (!ok) ok = QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    return ok ? true : fail(QStringLiteral("无法打开安装包所在文件夹：%1").arg(folder));
#endif
}

bool launchStandaloneHelper(const UpdateJob &job, const QString &jobFilePath, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QString overridePath = kl::envString("KYLINMEMO_UPDATE_HELPER_PATH");
    if (!overridePath.isEmpty()) {
        const QString canonical = QFileInfo(overridePath).canonicalFilePath();
        if (canonical.isEmpty() || !QFileInfo::exists(canonical))
            return fail(QStringLiteral("找不到指定的测试助手程序：%1").arg(overridePath));
#ifdef Q_OS_WIN
        if (canonical.endsWith(QStringLiteral(".bat"), Qt::CaseInsensitive)
            || canonical.endsWith(QStringLiteral(".cmd"), Qt::CaseInsensitive)) {
            if (QProcess::startDetached(QStringLiteral("cmd"),
                                        {QStringLiteral("/C"), canonical,
                                         QStringLiteral("--job"), jobFilePath},
                                        job.helperWorkDir))
                return true;
            return fail(QStringLiteral("无法启动测试助手脚本：%1").arg(canonical));
        }
#endif
        if (QProcess::startDetached(canonical, {QStringLiteral("--job"), jobFilePath},
                                    job.helperWorkDir))
            return true;
        return fail(QStringLiteral("无法启动测试助手程序：%1").arg(canonical));
    }

#ifdef Q_OS_WIN
    const QString expectedName = QStringLiteral("kylinmemo-updater.exe");
#else
    const QString expectedName = QStringLiteral("kylinmemo-updater");
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates{appDir + QLatin1Char('/') + expectedName};
#ifdef Q_OS_LINUX
    candidates.append(appDir + QStringLiteral("/../lib/kylinmemo/") + expectedName);
#endif
    QString source;
    for (const QString &candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile()) {
            source = info.canonicalFilePath();
            if (!source.isEmpty()) break;
        }
    }
    if (source.isEmpty())
        return fail(QStringLiteral("找不到随程序分发的独立安装助手 %1").arg(expectedName));

#ifdef Q_OS_LINUX
    // Linux 保留 previous 版本目录，助手留在其中运行时自带 $ORIGIN 定位包内 Qt5Core，且不需额外复制。
    if (QProcess::startDetached(source, {QStringLiteral("--job"), jobFilePath}, job.helperWorkDir))
        return true;
    return fail(QStringLiteral("无法启动独立安装助手：%1").arg(source));
#else
    // Windows 必须把正在运行的助手放到 {app} 之外，否则 Inno 覆盖 kylinmemo-updater.exe 时文件被占用。
    // 同时复制其所需 DLL 到助手工作目录，保证脱离 {app} 后独立可运行。
    const QString destDir = QDir(job.helperWorkDir).absolutePath();
    if (destDir.isEmpty() || !QDir().mkpath(destDir))
        return fail(QStringLiteral("无法创建助手工作目录"));
    const QString destExe = QDir(destDir).filePath(QStringLiteral("kylinmemo-updater.exe"));
    if (QFileInfo::exists(destExe) && !QFile::remove(destExe))
        return fail(QStringLiteral("无法替换旧的助手副本"));
    if (!QFile::copy(source, destExe))
        return fail(QStringLiteral("无法复制安装助手到独立工作目录"));

    const QStringList searchDirs{
#ifdef Q_OS_WIN
        loadedQt5CoreDir(),
#endif
        appDir, QLibraryInfo::location(QLibraryInfo::BinariesPath)};
    const QStringList dlls{QStringLiteral("Qt5Core.dll"),
                           QStringLiteral("libgcc_s_seh-1.dll"),
                           QStringLiteral("libstdc++-6.dll"),
                           QStringLiteral("libwinpthread-1.dll")};
    for (const QString &dll : dlls) {
        QString dllSource;
        for (const QString &dir : searchDirs) {
            const QString candidate = QDir(dir).filePath(dll);
            if (QFileInfo::exists(candidate)) { dllSource = candidate; break; }
        }
        if (dllSource.isEmpty()) {
            if (dll == QStringLiteral("Qt5Core.dll"))
                return fail(QStringLiteral("找不到 Qt5Core.dll，无法准备独立助手运行环境"));
            continue;  // MSVC 构建不需要 MinGW 运行库
        }
        const QString destDll = QDir(destDir).filePath(dll);
        if (QFileInfo::exists(destDll)) QFile::remove(destDll);
        if (!QFile::copy(dllSource, destDll))
            return fail(QStringLiteral("无法复制助手依赖库 %1").arg(dll));
    }
    if (QProcess::startDetached(destExe, {QStringLiteral("--job"), jobFilePath}, destDir))
        return true;
    return fail(QStringLiteral("无法启动独立安装助手：%1").arg(destExe));
#endif
}

} // namespace updates
} // namespace kl
