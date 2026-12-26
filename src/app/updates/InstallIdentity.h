#ifndef KYLINLIST_INSTALL_IDENTITY_H
#define KYLINLIST_INSTALL_IDENTITY_H

#include <QString>

namespace kl {
namespace updates {

// 安装身份由打包阶段写入 install-info.json，与数据库里的 installation_id 无关。
// 客户端用它选择与自己平台、架构、安装形式完全匹配的更新包。
struct InstallIdentity {
    QString product;   // 固定为 kylinlist
    QString platform;  // linux / windows
    QString version;   // 必须等于程序内置版本
    QString arch;      // arm64 / amd64
    QString variant;   // linux: system-qt|bundled-qt|user-bundle；windows: setup|portable

    bool isValid() const;
    bool isUserBundle() const;
    QString targetKey() const;  // "<platform>-<arch>-<variant>"，即发布目录名
};

QString currentBuildPlatform();
QString currentBuildArch();
QString currentBuildVariantChoices();  // 调试与提示用：当前平台允许的 variant 列表

// 解析 install-info.json，校验产品、平台、版本和架构是否与当前构建匹配。
InstallIdentity parseInstallInfoJson(const QByteArray &json, QString *error = nullptr);

// Linux 安装版只认实际可执行文件所属前缀及对应的安装形式，不能跨安装回退。
// 开发构建仍可用 KYLINLIST_UPDATE_INSTALL_INFO_PATH 注入测试身份。
InstallIdentity readInstallIdentityForExecutable(const QString &executablePath, QString *error = nullptr);
InstallIdentity readInstallIdentity(QString *error = nullptr);

} // namespace updates
} // namespace kl

#endif // KYLINLIST_INSTALL_IDENTITY_H
