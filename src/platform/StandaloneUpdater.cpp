#include "QtCompat.h"
#include "StandaloneUpdater.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QTemporaryDir>
#include <QThread>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace kl {
namespace updates {
namespace {

struct ScopedDirRemover {
    QString path;
    explicit ScopedDirRemover(const QString &p) : path(p) {}
    ~ScopedDirRemover()
    {
        if (!path.isEmpty()) {
            const QFileInfo info(path);
            if (info.isDir() && !info.isSymLink()) QDir(path).removeRecursively();
        }
    }
};

void appendTail(QString *tail, const QByteArray &chunk)
{
    if (!tail || chunk.isEmpty()) return;
    tail->append(QString::fromUtf8(chunk));
    if (tail->size() > 16384) tail->remove(0, tail->size() - 16384);
}

QString cleanMessageText(const QString &raw, int maxChars = 360)
{
    QString out;
    for (const QChar ch : raw) {
        const ushort u = ch.unicode();
        if (ch == QLatin1Char('\n') || ch == QLatin1Char('\t')) out.append(QLatin1Char(' '));
        else if (u >= 32 && u != 127) out.append(ch);
    }
    out = out.simplified();
    if (out.isEmpty()) return QStringLiteral("安装程序未返回详细输出");
    return out.right(maxChars);
}

QString relaunchPathFor(const UpdateJob &job)
{
    if (job.kind == QStringLiteral("user-bundle"))
        return QDir(job.installDir).filePath(QStringLiteral("current/bin/kylinmemo"));
    return QDir(job.installDir).filePath(QStringLiteral("kylinmemo.exe"));
}

QString installInfoPathFor(const UpdateJob &job)
{
    if (job.kind == QStringLiteral("user-bundle"))
        return QDir(job.installDir).filePath(QStringLiteral("current/share/kylinmemo/install-info.json"));
    return QDir(job.installDir).filePath(QStringLiteral("install-info.json"));
}

bool verifyInstalledInfo(const QString &path, const UpdateJob &job, QString *error)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink()) {
        if (error) *error = QStringLiteral("未找到新版本安装身份文件");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法读取新版本安装身份文件");
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        if (error) *error = QStringLiteral("新版本安装身份文件损坏");
        return false;
    }
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("product")).toString() != QStringLiteral("kylinmemo")
        || obj.value(QStringLiteral("platform")).toString() != job.platform
        || obj.value(QStringLiteral("variant")).toString() != job.variant
        || obj.value(QStringLiteral("arch")).toString() != job.arch
        || obj.value(QStringLiteral("version")).toString() != job.targetVersion) {
        if (error) *error = QStringLiteral("安装后身份版本或安装形式与目标不符（期望 %1 / %2）")
                                .arg(job.targetVersion, job.variant);
        return false;
    }
    return true;
}

bool relaunchApp(const UpdateJob &job)
{
    if (!job.relaunch) return false;
    const QString target = relaunchPathFor(job);
    if (!QFileInfo::exists(target)) return false;
#ifdef Q_OS_LINUX
    QString envProgram = QStringLiteral("/usr/bin/env");
    if (!QFileInfo(envProgram).isExecutable()) envProgram = QStringLiteral("/bin/env");
    QStringList args;
    const char *keys[] = {
        "LD_LIBRARY_PATH", "LD_PRELOAD", "LD_AUDIT",
        "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QT_QPA_PLATFORM",
        "QML2_IMPORT_PATH", "BASH_ENV", "ENV", "TAR_OPTIONS",
        "KYLINMEMO_DATA_DIR", "KYLINMEMO_UPDATE_INSTALL_INFO_PATH",
        "KYLINMEMO_UPDATE_FAKE_INSTALLER", "KYLINMEMO_UPDATE_HELPER_PATH"
    };
    for (const char *key : keys) {
        args << QStringLiteral("-u") << QString::fromLatin1(key);
    }
    args << target;
    return QProcess::startDetached(envProgram, args, QDir::homePath());
#else
    return QProcess::startDetached(target, QStringList(), job.installDir);
#endif
}

int runLinuxUserBundle(const UpdateJob &job, QString *stage, QString *message)
{
#ifdef Q_OS_LINUX
    const QString currentLink = QDir(job.installDir).filePath(QStringLiteral("current"));
    if (!QFileInfo(currentLink).isSymLink()) {
        *stage = QStringLiteral("install-dir");
        *message = QStringLiteral("当前安装目录不是受管用户级安装（缺少 current 符号链接）");
        return 10;
    }
    const QString parentOpt = QDir::cleanPath(job.installDir + QStringLiteral("/.."));
    if (!QDir().mkpath(parentOpt)) {
        *stage = QStringLiteral("stage-dir");
        *message = QStringLiteral("无法创建用户安装暂存父目录");
        return 11;
    }
    QTemporaryDir extractTemp(QDir(parentOpt).filePath(QStringLiteral(".kylinmemo-helper-extract-XXXXXX")));
    if (!extractTemp.isValid()) {
        *stage = QStringLiteral("stage-dir");
        *message = QStringLiteral("无法在用户目录创建安装解包暂存目录");
        return 12;
    }
    extractTemp.setAutoRemove(false);
    ScopedDirRemover cleanup(extractTemp.path());
    QFile::setPermissions(extractTemp.path(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    const QProcessEnvironment cleanEnv =
        cleanUpdaterProcessEnvironment(QProcessEnvironment::systemEnvironment());

    // 1) 解包到私有暂存目录（成员名已在进入助手前与刚才的复查中通过安全预检）。
    QString listError;
    if (!checkUserBundleTarArchive(job.packagePath, job.targetVersion, job.arch, 120000,
                                   &listError)) {
        *stage = QStringLiteral("archive-list");
        *message = listError;
        return 13;
    }
    const ChildRunResult extract = runChildProcess(
        systemTarPath(),
        {QStringLiteral("-xzf"), job.packagePath, QStringLiteral("-C"), extractTemp.path(),
         QStringLiteral("--no-same-owner"), QStringLiteral("--no-same-permissions")},
        cleanEnv, QDir::homePath(), 180000,
        QDir(job.helperWorkDir).filePath(QStringLiteral("extract.log")));
    if (!extract.started || extract.timedOut || extract.exitStatus != QProcess::NormalExit
        || extract.exitCode != 0) {
        *stage = QStringLiteral("extract");
        *message = extract.timedOut
            ? QStringLiteral("安装包解压超时")
            : QStringLiteral("安装包解压失败：%1").arg(cleanMessageText(extract.tailOutput));
        return 14;
    }

    const QString topDir = QStringLiteral("kylinmemo_%1_%2_user-bundle")
                              .arg(job.targetVersion, job.arch);
    const QString payloadDir = QDir(extractTemp.path()).filePath(topDir);
    const QFileInfo payloadInfo(payloadDir);
    if (!payloadInfo.isDir() || payloadInfo.isSymLink()) {
        *stage = QStringLiteral("payload-dir");
        *message = QStringLiteral("解包后未找到预期的顶层安装目录");
        return 15;
    }

    // 2) 全量哈希/regular_tree/install-info/新助手存在性自检（复用 payload.sh，路径走位置参数）。
    const QString checkScript = QStringLiteral(
        "set -eu\n"
        "source \"$1/bin/payload.sh\"\n"
        "check_payload \"$1\"\n"
        "identity \"$2\" \"$3\" user-bundle | cmp -s - \"$1/share/kylinmemo/install-info.json\"\n"
        "[[ -f \"$1/lib/kylinmemo/kylinmemo-updater\" && -x \"$1/lib/kylinmemo/kylinmemo-updater\" ]]\n");
    const ChildRunResult check = runChildProcess(
        QStringLiteral("/bin/bash"),
        {QStringLiteral("-p"), QStringLiteral("-c"), checkScript,
         QStringLiteral("kl-update-check"), payloadDir, job.targetVersion, job.arch},
        cleanEnv, QDir::homePath(), 120000,
        QDir(job.helperWorkDir).filePath(QStringLiteral("payload-check.log")));
    if (!check.started || check.timedOut || check.exitStatus != QProcess::NormalExit
        || check.exitCode != 0) {
        *stage = QStringLiteral("payload-check");
        *message = check.timedOut
            ? QStringLiteral("安装包内容自检超时")
            : QStringLiteral("安装包内容哈希或安装身份自检未通过，未修改现有安装");
        return 16;
    }

    if (isProcessAlive(job.oldPid)) {
        *stage = QStringLiteral("still-running");
        *message = QStringLiteral("旧程序进程仍在运行，已中止安装");
        return 17;
    }

    // 3) 复用包内 transaction.sh（内部再做暂存复制、35s 隔离启动自检与 current 原子切换）。
    const QString transactionScript = QDir(payloadDir).filePath(QStringLiteral("bin/kylinmemo-setup.sh"));
    const ChildRunResult tx = runChildProcess(
        QStringLiteral("/bin/bash"), {QStringLiteral("-p"), transactionScript, QStringLiteral("install")},
        cleanEnv, QDir::homePath(), job.installTimeoutMs,
        QDir(job.helperWorkDir).filePath(QStringLiteral("transaction.log")));
    if (!tx.started || tx.timedOut || tx.exitStatus != QProcess::NormalExit || tx.exitCode != 0) {
        *stage = tx.timedOut ? QStringLiteral("transaction-timeout") : QStringLiteral("transaction");
        *message = tx.timedOut
            ? QStringLiteral("用户级安装事务超时，原版本入口未被替换")
            : QStringLiteral("用户级安装未完成（退出码 %1）：%2，原版本入口未被替换")
                  .arg(tx.exitCode).arg(cleanMessageText(tx.tailOutput));
        return tx.exitCode > 0 ? tx.exitCode : 18;
    }

    // 4) 复核 current 指向受管 versions/ 目录且 install-info 已是目标版本与 user-bundle。
    const QString versionsRoot = QFileInfo(QDir(job.installDir).filePath(QStringLiteral("versions")))
                                     .canonicalFilePath();
    const QString currentCanonical = QFileInfo(currentLink).canonicalFilePath();
    if (versionsRoot.isEmpty() || currentCanonical.isEmpty()
        || !currentCanonical.startsWith(versionsRoot + QLatin1Char('/'))) {
        *stage = QStringLiteral("post-switch-link");
        *message = QStringLiteral("安装后 current 入口指向非预期目录");
        return 19;
    }
    if (!verifyInstalledInfo(installInfoPathFor(job), job, message)) {
        *stage = QStringLiteral("post-switch-info");
        return 20;
    }
    *stage = QStringLiteral("done");
    *message = QStringLiteral("用户级更新已安装并切换，正在重新启动。");
    return 0;
#else
    Q_UNUSED(job);
    *stage = QStringLiteral("platform");
    *message = QStringLiteral("user-bundle 任务只能在 Linux 上由独立助手执行");
    return 21;
#endif
}

int runWindowsSetup(const UpdateJob &job, QString *stage, QString *message)
{
#ifdef Q_OS_WIN
    const QString workDir = QDir(job.helperWorkDir).absolutePath();
    const QStringList args = {
        QStringLiteral("/VERYSILENT"),
        QStringLiteral("/SUPPRESSMSGBOXES"),
        QStringLiteral("/NORESTART"),
        QStringLiteral("/NOCANCEL"),
        QStringLiteral("/SP-"),
        QStringLiteral("/DIR=") + job.installDir,
        QStringLiteral("/LOG=") + QDir(workDir).filePath(QStringLiteral("inno-setup.log"))
    };
    const ChildRunResult setup = runChildProcess(
        job.packagePath, args, QProcessEnvironment::systemEnvironment(),
        QDir::tempPath(), job.installTimeoutMs,
        QDir(workDir).filePath(QStringLiteral("setup-stdout.log")));
    if (!setup.started || setup.timedOut || setup.exitStatus != QProcess::NormalExit
        || setup.exitCode != 0) {
        *stage = setup.timedOut ? QStringLiteral("setup-timeout") : QStringLiteral("setup");
        *message = setup.timedOut
            ? QStringLiteral("Windows 安装程序等待进程结束超时，未强制结束你的应用")
            : QStringLiteral("Windows 安装程序返回错误码 %1（详见安装日志）").arg(setup.exitCode);
        return setup.exitCode > 0 && setup.exitCode < 200 ? setup.exitCode : 22;
    }

    // 部分 Inno 启动器进程先退出而子安装进程仍在写文件：以 install-info.json 为目标版本为准轮询确认。
    QElapsedTimer settleClock;
    settleClock.start();
    QString infoError;
    while (settleClock.elapsed() < 30000) {
        if (verifyInstalledInfo(installInfoPathFor(job), job, &infoError)) {
            *stage = QStringLiteral("done");
            *message = QStringLiteral("安装程序已完成并核对版本，正在重新启动。");
            return 0;
        }
        QThread::msleep(250);
    }
    *stage = QStringLiteral("setup-version-check");
    *message = QStringLiteral("安装程序已退出，但目标目录版本未在限定时间内变为 %1：%2")
                   .arg(job.targetVersion, infoError);
    return 23;
#else
    Q_UNUSED(job);
    *stage = QStringLiteral("platform");
    *message = QStringLiteral("setup 任务只能在 Windows 上由独立助手执行");
    return 24;
#endif
}

} // namespace

bool isProcessAlive(qint64 pid)
{
    if (pid <= 0 || pid > 2147483647) return false;
#ifdef Q_OS_WIN
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!handle) return false;
    const DWORD result = WaitForSingleObject(handle, 0);
    CloseHandle(handle);
    return result == WAIT_TIMEOUT;
#else
    if (::kill(static_cast<pid_t>(pid), 0) != 0) return errno == EPERM;
    QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
    if (statFile.open(QIODevice::ReadOnly)) {
        const QByteArray stat = statFile.read(8192);
        const int closeParen = stat.lastIndexOf(')');
        if (closeParen >= 0 && closeParen + 2 < stat.size()) {
            const char state = stat.at(closeParen + 2);
            if (state == 'Z' || state == 'X') return false;
        }
    }
    return true;
#endif
}

QString systemSetsidPath()
{
#ifdef Q_OS_LINUX
    if (QFileInfo(QStringLiteral("/usr/bin/setsid")).isExecutable())
        return QStringLiteral("/usr/bin/setsid");
    if (QFileInfo(QStringLiteral("/bin/setsid")).isExecutable())
        return QStringLiteral("/bin/setsid");
#endif
    return QString();
}

ChildRunResult runChildProcess(const QString &program, const QStringList &args,
                               const QProcessEnvironment &env, const QString &workingDir,
                               int timeoutMs, const QString &logFilePath)
{
    ChildRunResult result;
    QString actualProgram = program;
    QStringList actualArgs = args;
    const QString setsid = systemSetsidPath();
    const bool useSession = !setsid.isEmpty();
    if (useSession) {
        actualProgram = setsid;
        actualArgs = QStringList{program} + args;
    }

    QProcess process;
    process.setProcessEnvironment(env);
    if (!workingDir.isEmpty()) process.setWorkingDirectory(workingDir);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setProgram(actualProgram);
    process.setArguments(actualArgs);

    QFile logFile;
    bool logOpen = false;
    if (!logFilePath.isEmpty()) {
        logFile.setFileName(logFilePath);
        logOpen = logFile.open(QIODevice::WriteOnly | QIODevice::Append);
    }

    process.start(QIODevice::ReadOnly);
    if (!process.waitForStarted(5000)) {
        result.started = false;
        result.exitCode = -1;
        QString tail;
        appendTail(&tail, process.errorString().toUtf8());
        result.tailOutput = cleanMessageText(tail);
        return result;
    }
    result.started = true;
    QElapsedTimer clock;
    clock.start();
    QString tail;
    qint64 logged = 0;
    const qint64 maxLogBytes = 8LL * 1024 * 1024;
    while (true) {
        if (process.state() != QProcess::NotRunning) process.waitForFinished(100);
        const QByteArray chunk = process.readAll();
        if (!chunk.isEmpty()) {
            appendTail(&tail, chunk);
            if (logOpen && logged < maxLogBytes) {
                const qint64 toWrite = qMin<qint64>(chunk.size(), maxLogBytes - logged);
                logFile.write(chunk.constData(), toWrite);
                logged += toWrite;
            }
        }
        if (process.state() == QProcess::NotRunning) break;
        if (clock.elapsed() > timeoutMs) {
            result.timedOut = true;
#ifdef Q_OS_LINUX
            // 先给进程组发 TERM，让 transaction.sh 的 EXIT trap 有机会清理自身暂存目录。
            const qint64 childPid = static_cast<qint64>(process.processId());
            if (useSession && childPid > 0) {
                ::kill(-static_cast<pid_t>(childPid), SIGTERM);
                QElapsedTimer grace;
                grace.start();
                while (process.state() != QProcess::NotRunning && grace.elapsed() < 3000)
                    process.waitForFinished(100);
            }
#endif
            if (process.state() != QProcess::NotRunning) {
                process.kill();
            }
            process.waitForFinished(5000);
            const QByteArray rest = process.readAll();
            if (!rest.isEmpty()) {
                appendTail(&tail, rest);
                if (logOpen) logFile.write(rest);
            }
            break;
        }
    }
    if (logOpen) logFile.close();
    result.exitStatus = process.exitStatus();
    result.exitCode = process.exitCode();
    result.tailOutput = tail;
    return result;
}

bool waitForOldProcessAndLock(const UpdateJob &job, QLockFile &appLock, QString *error)
{
    QDir().mkpath(QFileInfo(job.lockFilePath).absolutePath());
    appLock.setStaleLockTime(30000);
    QElapsedTimer clock;
    clock.start();
    while (true) {
        if (!isProcessAlive(job.oldPid)) {
            if (appLock.isLocked() || appLock.tryLock(0)) {
                if (error) error->clear();
                return true;
            }
        }
        if (clock.elapsed() >= job.waitExitTimeoutMs) break;
        QThread::msleep(200);
    }
    if (error) {
        *error = isProcessAlive(job.oldPid)
            ? QStringLiteral("等待旧程序进程退出超时，未修改任何程序文件")
            : QStringLiteral("旧程序单实例锁在限定时间内未释放，未修改任何程序文件");
    }
    return false;
}

bool writeHelperResultJson(const UpdateJob &job, bool done, bool ok, int exitCode,
                           const QString &stage, const QString &message)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("schemaVersion"), 1);
    obj.insert(QStringLiteral("jobId"), job.jobId);
    obj.insert(QStringLiteral("done"), done);
    obj.insert(QStringLiteral("ok"), ok);
    obj.insert(QStringLiteral("exitCode"), exitCode);
    obj.insert(QStringLiteral("stage"), stage);
    obj.insert(QStringLiteral("message"), message.left(600));
    obj.insert(QStringLiteral("finishedAtUtcMs"),
               static_cast<double>(QDateTime::currentMSecsSinceEpoch()));
    const QString path = helperResultFilePath(job);
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    QString error;
    if (writeAtomically0600(path, bytes, &error)) return true;
#ifdef Q_OS_WIN
    // Windows 上并发读取可能短暂阻止替换 result.json；在释放单实例锁前重试终态写入。
    for (int attempt = 0; done && attempt < 10; ++attempt) {
        QThread::msleep(30);
        if (writeAtomically0600(path, bytes, &error)) return true;
    }
#endif
    qWarning("Cannot write update helper result: %s", qPrintable(error));
    return false;
}

int runStandaloneUpdaterJob(const QString &jobFilePath)
{
    const QFileInfo fileInfo(jobFilePath);
    if (jobFilePath.isEmpty() || !fileInfo.isFile() || fileInfo.isSymLink()
        || fileInfo.size() <= 0 || fileInfo.size() > 1024 * 1024) {
        return 2;
    }
    QFile file(jobFilePath);
    if (!file.open(QIODevice::ReadOnly)) return 2;
    UpdateJob job;
    QString error;
    if (!parseUpdateJobJson(file.readAll(), &job, &error)) {
        qWarning("Invalid update job: %s", qPrintable(error));
        return 2;
    }
    file.close();

    QDir().mkpath(job.helperWorkDir);
    const QFileInfo workInfo(job.helperWorkDir);
    if (!workInfo.isDir() || workInfo.isSymLink()) return 2;

    // 终态输出：先落 result.json，再释放单实例锁，最后才尝试重启程序。
    // 这样下次启动（或超时回退重启）都能读到完整结果，且不会在进程启动后才发现缺文件。
    const auto finish = [&](bool ok, int exitCode, const QString &stage,
                            const QString &message, QLockFile *heldLock) -> int {
        writeHelperResultJson(job, true, ok, exitCode, stage, message);
        if (heldLock && heldLock->isLocked()) heldLock->unlock();
        if (!isProcessAlive(job.oldPid)) relaunchApp(job);
        return ok ? 0 : (exitCode > 0 && exitCode < 255 ? exitCode : 1);
    };

    writeHelperResultJson(job, false, false, -1, QStringLiteral("starting"),
                          QStringLiteral("安装助手已启动"));

    PackageKind kindEnum;
    if (!packageKindFromName(job.kind, &kindEnum)) {
        QLockFile unusedLock(job.lockFilePath);
        return finish(false, 2, QStringLiteral("job-kind"), QStringLiteral("不支持的任务类型"), &unusedLock);
    }

    // 1) 交接前再次核对安装包（应用校验之后到助手执行之间可能经过等待）。
    if (!verifyPackageFile(job.packagePath, job.packageSize, job.packageSha256, kindEnum, &error)) {
        QLockFile unusedLock(job.lockFilePath);
        return finish(false, 4, QStringLiteral("verify-before-wait"), error, &unusedLock);
    }

    // 2) 等待旧进程退出并持有单实例锁，阻止第三方在切换中途拉起第二个实例。
    QLockFile appLock(job.lockFilePath);
    if (!waitForOldProcessAndLock(job, appLock, &error)) {
        return finish(false, 3, QStringLiteral("wait-exit"), error, &appLock);
    }

    // 3) 拿到锁后再做一次完整哈希校验，防等待期间文件被替换。
    if (!verifyPackageFile(job.packagePath, job.packageSize, job.packageSha256, kindEnum, &error)) {
        return finish(false, 4, QStringLiteral("verify-after-lock"), error, &appLock);
    }

    // 测试钩子：仅显式设置环境变量时执行假安装脚本（验证等待/锁/结果/重启流程，不动真实系统）。
    const QString fakeInstaller = kl::envString("KYLINMEMO_UPDATE_FAKE_INSTALLER");
    if (!fakeInstaller.isEmpty()) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("KYLINMEMO_UPDATE_FAKE_INSTALLER"));
        QString program;
        QStringList args;
#ifdef Q_OS_WIN
        program = QStringLiteral("cmd");
        args = QStringList{QStringLiteral("/C"), fakeInstaller, job.packagePath};
#else
        program = QStringLiteral("/bin/sh");
        args = QStringList{fakeInstaller, job.packagePath};
#endif
        const ChildRunResult fake = runChildProcess(
            program, args, env, QDir::homePath(), job.installTimeoutMs,
            QDir(job.helperWorkDir).filePath(QStringLiteral("fake-installer.log")));
        if (fake.started && !fake.timedOut && fake.exitStatus == QProcess::NormalExit
            && fake.exitCode == 0) {
            return finish(true, 0, QStringLiteral("done"),
                          QStringLiteral("测试安装器已执行完成"), &appLock);
        }
        return finish(false, fake.exitCode > 0 ? fake.exitCode : 5,
                      fake.timedOut ? QStringLiteral("fake-timeout") : QStringLiteral("fake"),
                      fake.timedOut ? QStringLiteral("测试安装器执行超时")
                                    : QStringLiteral("测试安装器失败：%1").arg(cleanMessageText(fake.tailOutput)),
                      &appLock);
    }

    QString stage, message;
    int code = 1;
    if (job.kind == QStringLiteral("user-bundle")) {
        code = runLinuxUserBundle(job, &stage, &message);
    } else if (job.kind == QStringLiteral("setup")) {
        code = runWindowsSetup(job, &stage, &message);
    }
    return finish(code == 0, code, stage, message, &appLock);
}

} // namespace updates
} // namespace kl
