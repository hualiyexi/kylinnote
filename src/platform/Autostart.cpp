#include "Autostart.h"
#include "../app/Branding.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_WIN
#include <QSettings>
#else
#include "../app/updates/InstallIdentity.h"
#include <QSaveFile>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kl {
namespace {

QStringList &argumentsStorage()
{
    // 默认登录自拉走后台模式，不抢用户焦点；调用方可覆盖
    static QStringList args = { QStringLiteral("--background") };
    return args;
}

QString executablePath()
{
    // 自包含 Linux 包里真身位于 /usr/lib/kylinlist，自启必须走 /usr/bin 的
    // 启动脚本才能拿到随包 Qt 库与插件路径
#ifdef KYLINLIST_AUTOSTART_EXEC
    return QStringLiteral(KYLINLIST_AUTOSTART_EXEC);
#else
    return QCoreApplication::applicationFilePath();
#endif
}

#ifdef Q_OS_WIN

const QString kRunKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString kValueName = QStringLiteral("KylinList");

QString windowsCommandLine()
{
    // Run 键按命令行解析：路径必须加双引号（支持中文/空格路径）
    QString cmd = QLatin1Char('"') + QDir::toNativeSeparators(executablePath()) + QLatin1Char('"');
    const QStringList args = argumentsStorage();
    if (!args.isEmpty()) {
        cmd += QLatin1Char(' ') + args.join(QLatin1Char(' '));
    }
    return cmd;
}

#else

// freedesktop Desktop Entry 规范：Exec 含空白/特殊字符的参数必须双引号包裹，
// 引号内部的 ` " $ \ 需要反斜杠转义（保留字 % 需写成 %%）
QString quoteExecArgument(const QString &arg, bool needQuote = false)
{
    static const QString special = QStringLiteral(" \t\r\n\"'`\\$><~|&;*?#()%");
    if (arg.isEmpty()) {
        return QStringLiteral("\"\"");
    }
    for (const QChar &c : arg) {
        if (special.contains(c)) {
            needQuote = true;
            break;
        }
    }
    if (!needQuote) {
        return arg;
    }
    QString escaped;
    escaped.reserve(arg.size() + 2);
    for (const QChar &c : arg) {
        if (c == QLatin1Char('\\') || c == QLatin1Char('"') || c == QLatin1Char('`')
            || c == QLatin1Char('$')) {
            escaped.append(QLatin1Char('\\'));
        }
        escaped.append(c);
    }
    escaped.replace(QLatin1Char('%'), QStringLiteral("%%"));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString escapeDesktopValue(QString value)
{
    // Desktop string escaping is applied before Exec's command-line unquoting.
    // In particular, a literal backslash inside a quoted argument needs four
    // backslashes in the .desktop file; a literal '$' needs two before it.
    value.replace(QStringLiteral("\\"), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    value.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
    value.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return value;
}

const QString kUserMarker = QStringLiteral("X-KylinList-Managed=user-bundle");

struct DesktopEntry {
    QString path;
    QString command; // 已按 Exec 和 desktop 两层转义，不含启动参数
    bool userBundle;
};

bool safeUserDirectory(const QString &path)
{
    // mkpath 之前检查最近已存在的父目录，避免经配置目录的链接写入别处。
    QFileInfo dir(path);
    while (!dir.exists()) {
        if (dir.isSymLink() || dir.isRoot()) return false;
        dir.setFile(dir.absolutePath());
    }
    return dir.isDir() && dir.ownerId() == ::geteuid()
        && dir.canonicalFilePath() == dir.absoluteFilePath();
}

DesktopEntry desktopEntry()
{
    const auto identity = updates::readInstallIdentity();
    const QString home = QDir::homePath();
    if (identity.isUserBundle()) {
        if (!qEnvironmentVariable("HOME").startsWith(QLatin1Char('/'))) return {};
        QString config = qEnvironmentVariable("XDG_CONFIG_HOME");
        if (!config.startsWith(QLatin1Char('/'))) config = home + QStringLiteral("/.config");
        const QString dir = QDir(config).filePath(QStringLiteral("autostart"));
        if (!safeUserDirectory(dir)) return {};
        // 与用户安装器的卸载检查保持一致：走 current，不固化版本；无空格也加引号。
        const QString wrapper = home + QStringLiteral("/.local/opt/kylinlist/current/bin/kylinlist");
        return {dir + QStringLiteral("/kylinlist-user.desktop"),
                escapeDesktopValue(quoteExecArgument(wrapper, true)), true};
    }
    // 安装身份丢失的 bundle 不能回退到 deb 的自启文件或 /usr/bin 启动脚本。
    if (!identity.isValid() && QCoreApplication::applicationFilePath().endsWith(
            QStringLiteral("/lib/kylinlist/kylinlist"))) return {};
    return {home + QStringLiteral("/.config/autostart/kylinlist.desktop"),
            escapeDesktopValue(quoteExecArgument(executablePath())), false};
}

bool isManagedUserEntry(const DesktopEntry &entry)
{
    // 与安装器一致，不接管符号链接、硬链接、其他用户的文件或重复的管理键。
    struct stat info;
    if (::lstat(QFile::encodeName(entry.path).constData(), &info) != 0 || !S_ISREG(info.st_mode)
        || info.st_uid != ::geteuid() || info.st_nlink != 1) return false;
    QFile file(entry.path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray command = "Exec=" + entry.command.toUtf8();
    bool sawGroup = false, inEntry = false, managed = false, matched = false;
    while (!file.atEnd()) {
        QByteArray line = file.readLine();
        if (line.isNull()) return false;
        if (line.endsWith('\n')) line.chop(1);
        if (line.startsWith('[')) {
            inEntry = line == "[Desktop Entry]";
            if (inEntry && sawGroup) return false;
            sawGroup = true;
        } else if (line.startsWith("X-KylinList-Managed=")) {
            if (!inEntry || managed || line != kUserMarker.toUtf8()) return false;
            managed = true;
        } else if (line.startsWith("Exec=")) {
            // 参数可由 setArguments() 修改，入口本身必须完全匹配。
            if (!inEntry || matched || (line != command && !line.startsWith(command + ' '))) return false;
            matched = true;
        }
    }
    return managed && matched;
}

QString linuxExecLine(const DesktopEntry &entry)
{
    QString line = entry.command;
    for (const QString &arg : argumentsStorage())
        line += QLatin1Char(' ') + escapeDesktopValue(quoteExecArgument(arg));
    return line;
}

#endif

} // namespace

QString Autostart::filePath()
{
#ifdef Q_OS_WIN
    return kRunKey + QLatin1Char('\\') + kValueName;
#else
    return desktopEntry().path;
#endif
}

bool Autostart::isInstalled()
{
#ifdef Q_OS_WIN
    QSettings reg(kRunKey, QSettings::NativeFormat);
    return reg.contains(kValueName);
#else
    const auto entry = desktopEntry();
    return !entry.path.isEmpty()
        && (entry.userBundle ? isManagedUserEntry(entry) : QFile::exists(entry.path));
#endif
}

bool Autostart::setEnabled(bool enabled, QString *error)
{
#ifdef Q_OS_WIN
    QSettings reg(kRunKey, QSettings::NativeFormat);
    if (enabled) {
        reg.setValue(kValueName, windowsCommandLine());
    } else {
        reg.remove(kValueName);
    }
    reg.sync();
    if (reg.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("写入注册表自启项失败: ") + filePath();
        }
        return false;
    }
    return true;
#else
    const auto entry = desktopEntry();
    const QString &path = entry.path;
    if (path.isEmpty()) {
        if (error) *error = QStringLiteral("无法确定自启项的安装身份或用户目录");
        return false;
    }
    const QFileInfo info(path);
    if (entry.userBundle && (info.isSymLink() || info.exists()) && !isManagedUserEntry(entry)) {
        if (error) *error = QStringLiteral("自启文件不受本程序管理，拒绝修改: ") + path;
        return false;
    }
    if (!enabled) {
        if (QFile::exists(path) && !QFile::remove(path)) {
            if (error) {
                *error = QStringLiteral("无法删除自启文件: ") + path;
            }
            return false;
        }
        return true;
    }

    QDir dir = QFileInfo(path).absoluteDir();
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        if (error) {
            *error = QStringLiteral("无法创建目录: ") + dir.absolutePath();
        }
        return false;
    }

    QString content = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Version=1.0\n"
        "Name=%2\n"
        "GenericName=Entity List\n"
        "Comment=%2：本地任务与桌面便签\n"
        "Exec=%1\n"
        "Icon=kylinlist\n"
        "Terminal=false\n"
        "NoDisplay=false\n"
        "Categories=Utility;\n"
        "StartupNotify=false\n"
        "X-GNOME-Autostart-enabled=true\n"
        "X-KDE-autostart-after=panel\n"
        "Hidden=false\n").arg(linuxExecLine(entry), escapeDesktopValue(Branding::displayName()));
    if (entry.userBundle) content += kUserMarker + QLatin1Char('\n');

    // 原子替换，写入中断也不会留下只有一半内容、缺少管理标记的文件。
    QSaveFile file(path);
    const QByteArray bytes = content.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()
        || !file.setPermissions(file.permissions() | QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)
        || !file.commit()) {
        if (error) *error = QStringLiteral("无法写入 ") + path + QStringLiteral(": ") + file.errorString();
        return false;
    }
    return true;
#endif
}

bool Autostart::ensureInstalled(QString *error)
{
    return setEnabled(true, error);
}

QStringList Autostart::arguments()
{
    return argumentsStorage();
}

void Autostart::setArguments(const QStringList &arguments)
{
    argumentsStorage() = arguments;
}

} // namespace kl
