#ifndef KYLINMEMO_STANDALONE_UPDATER_H
#define KYLINMEMO_STANDALONE_UPDATER_H

#include <QLockFile>
#include <QProcess>
#include <QString>
#include <QStringList>

#include "UpdateJob.h"

namespace kl {
namespace updates {

// 独立安装助手核心逻辑：只用 QtCore，可单独编成 kylinmemo-updater，也可编入 CTest 单测。
// 职责边界：
// 1. 校验任务 JSON 与包大小/SHA-256/魔数；2. 等待旧 PID 退出并获取单实例锁（互斥新实例启动）；
// 3. Linux rootless：安全解包 + payload.sh check_payload + install-info 校验，复用包内
//    kylinmemo-setup.sh 的暂存/启动自检/原子切换；4. Windows：等待 Inno Setup 子进程结束并核对版本；
// 5. 结果写 result.json 后才释放锁并重启应用；应用下次初始化成功后才清理缓存与任务目录。

struct ChildRunResult {
    bool started = false;
    bool timedOut = false;
    int exitCode = -1;
    QProcess::ExitStatus exitStatus = QProcess::NormalExit;
    QString tailOutput;
};

bool isProcessAlive(qint64 pid);
QString systemSetsidPath();

ChildRunResult runChildProcess(const QString &program, const QStringList &args,
                               const QProcessEnvironment &env, const QString &workingDir,
                               int timeoutMs, const QString &logFilePath = QString());

// 等待旧进程消失并获取（并保持）appLock；返回 true 后由调用方在完成后 unlock。
bool waitForOldProcessAndLock(const UpdateJob &job, QLockFile &appLock, QString *error = nullptr);

bool writeHelperResultJson(const UpdateJob &job, bool done, bool ok, int exitCode,
                           const QString &stage, const QString &message);

int runStandaloneUpdaterJob(const QString &jobFilePath);

} // namespace updates
} // namespace kl

#endif // KYLINMEMO_STANDALONE_UPDATER_H
