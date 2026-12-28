#ifndef KYLINMEMO_UPDATE_INSTALLER_H
#define KYLINMEMO_UPDATE_INSTALLER_H

#include <QString>

namespace kl {
namespace updates {

// 安装前再次核对本地安装包：字节数与 SHA-256 都一致才允许交接。
bool verifyInstallerFile(const QString &filePath, qint64 expectedSize, const QString &expectedSha256,
                         QString *error = nullptr);

// 把已校验的安装包交给系统安装流程（deb 图形安装器 / 假安装器测试钩子）。
// 返回 true 只表示“已成功交给安装器”，不代表安装完成。
// 测试钩子：设置 KYLINMEMO_UPDATE_FAKE_INSTALLER 为脚本路径时改用该脚本执行交接。
// 绝不用于 zip 或不可信明文 HTTP 下的 exe/tar.gz：那些一律走 revealPackageInFileManager。
bool handOffToInstaller(const QString &filePath, QString *error = nullptr);

// 只展示文件所在位置供用户手动核对安装，绝不执行该文件，也绝不退出当前应用。
// Windows 用 explorer /select,（失败回退打开所在目录），Linux 用干净环境的 xdg-open 打开所在目录。
bool revealPackageInFileManager(const QString &filePath, QString *error = nullptr);

struct UpdateJob;
// 启动独立助手执行已落盘的 job.json。Windows 会把助手 exe 与 Qt5Core/运行时 DLL 复制到
// job.helperWorkDir 运行，避免 Inno 覆盖正在运行的助手；Linux 直接在旧版本目录运行（保留 previous）。
// 测试钩子：KYLINMEMO_UPDATE_HELPER_PATH 指定替代可执行文件时直接启动它。
bool launchStandaloneHelper(const UpdateJob &job, const QString &jobFilePath, QString *error = nullptr);

} // namespace updates
} // namespace kl

#endif // KYLINMEMO_UPDATE_INSTALLER_H
