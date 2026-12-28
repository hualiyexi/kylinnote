#include "QtCompat.h"
#include "Branding.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QPixmap>
#include <QSize>

#include "../Common.h"
#include "BrandingLogoData.h"

namespace kl {
namespace Branding {
namespace {

const QString kDefaultDisplayName = QStringLiteral("麒麟备忘录");
const QString kManifestName = QStringLiteral("branding.json");
const QString kDisplayNameKey = QStringLiteral("displayName");
const QString kLogoKey = QStringLiteral("logo");
// displayName 去除首尾空白后非空且最长 80 个字符，否则视为无效并保持默认。
const int kMaxDisplayNameLength = 80;

// load() 之后缓存的结果，仅主线程使用。
struct State {
    QString displayName = kDefaultDisplayName;  // 未 load 过时也是默认名
    QString configDir;   // 命中的配置目录；未命中为空
    QString logoPath;    // 解析后的 logo 绝对路径；未配置为空
    bool iconResolved = false;  // 当前 load 周期内是否已尝试构建图标
    QIcon icon;          // 缓存图标；未配置或加载失败时为 null
};

State &state()
{
    static State cache;
    return cache;
}

// 主线程专用：是否已向当前应用生命周期注册静态图标缓存清理回调。
bool iconCleanupRegistered = false;

// QCoreApplication/QApplication 析构开头会执行 post routines，早于进程级静态
// 析构和 Qt 插件卸载。自定义 QIcon 可能由 qsvgicon 等可卸载插件引擎支撑，
// 必须先在这里释放静态缓存，避免退出时 QIcon 析构调用已卸载插件代码。
void clearIconCacheAtApplicationExit()
{
    State &s = state();
    s.icon = QIcon();
    s.iconResolved = false;
    iconCleanupRegistered = false;
}

void ensureIconCleanupRegistered()
{
    if (iconCleanupRegistered)
        return;
    iconCleanupRegistered = true;
    qAddPostRoutine(clearIconCacheAtApplicationExit);
}

// 按优先级返回第一个存在 branding.json 的目录；都没有则返回空串。
// 某个候选目录缺文件不算错误，继续找下一个；全部未命中走默认。
QString resolveConfigDirectory()
{
    QStringList candidates;
    const QString overrideDir = kl::envString("KYLINMEMO_BRANDING_DIR").trimmed();
    if (!overrideDir.isEmpty())
        candidates << QDir(overrideDir).absolutePath();
    candidates << QDir(dataDirPath() + QStringLiteral("/branding")).absolutePath();
    if (QCoreApplication::instance())
        candidates << QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/branding")).absolutePath();
#ifdef Q_OS_LINUX
    candidates << QStringLiteral("/etc/kylinmemo/branding");
#endif
    for (const QString &candidate : candidates) {
        if (candidate.isEmpty()) continue;
        if (QFileInfo(candidate, kManifestName).isFile())
            return candidate;
    }
    return QString();
}

// 单个键无效只影响该键（保持默认），不阻止其余键生效，也不阻止启动。
void applyDisplayName(const QString &manifestPath, const QJsonValue &value)
{
    if (!value.isString()) {
        qWarning() << "[kylinmemo] Branding: displayName 必须是字符串，保持默认:" << manifestPath;
        return;
    }
    const QString name = value.toString().trimmed();
    if (name.isEmpty()) {
        qWarning() << "[kylinmemo] Branding: displayName 不能为空白，保持默认:" << manifestPath;
        return;
    }
    if (name.size() > kMaxDisplayNameLength) {
        qWarning() << "[kylinmemo] Branding: displayName 超过" << kMaxDisplayNameLength
                   << "个字符，保持默认:" << manifestPath;
        return;
    }
    state().displayName = name;
}

void applyLogo(const QString &configDir, const QString &manifestPath, const QJsonValue &value)
{
    if (!value.isString()) {
        qWarning() << "[kylinmemo] Branding: logo 必须是字符串，忽略自定义图标:" << manifestPath;
        return;
    }
    const QString logo = value.toString().trimmed();
    if (logo.isEmpty()) {
        qWarning() << "[kylinmemo] Branding: logo 不能为空字符串，忽略自定义图标:" << manifestPath;
        return;
    }
    // 相对路径相对配置目录解析；也允许指向本机任意绝对路径。
        state().logoPath = QDir::isAbsolutePath(logo)
            ? QDir::cleanPath(logo)
            : QDir::cleanPath(configDir + QLatin1Char('/') + logo);
}

bool hasGuiApplication()
{
    return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr;
}

QIcon buildDefaultIcon()
{
    QIcon icon;
    for (const detail::EmbeddedIconPng &entry : detail::kBrandIconPngs) {
        const QImage image = QImage::fromData(entry.data, static_cast<int>(entry.byteSize), "PNG");
        if (image.isNull()) {
            qWarning() << "[kylinmemo] Branding: 内嵌品牌图标解码失败，跳过尺寸:" << entry.size;
            continue;
        }
        const QPixmap pixmap = QPixmap::fromImage(image);
        if (!pixmap.isNull())
            icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace

void load()
{
    State &s = state();
    // 先整体恢复默认，保证重复 load 总是反映当前配置。
    s.displayName = kDefaultDisplayName;
    s.configDir.clear();
    s.logoPath.clear();
    s.iconResolved = false;
    s.icon = QIcon();

    const QString configDir = resolveConfigDirectory();
    if (configDir.isEmpty()) return;  // 未部署品牌配置属正常情况，静默走默认
    s.configDir = configDir;

    const QString manifestPath = QDir(configDir).filePath(kManifestName);
    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "[kylinmemo] Branding: 无法读取配置，使用默认品牌:" << manifestPath
                   << ":" << file.errorString();
        return;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (parseError.error != QJsonParseError::NoError) {
        qWarning() << "[kylinmemo] Branding: 配置不是合法 JSON，使用默认品牌:" << manifestPath
                   << ":" << parseError.errorString();
        return;
    }
    if (!doc.isObject()) {
        qWarning() << "[kylinmemo] Branding: 配置根节点必须是 JSON 对象，使用默认品牌:" << manifestPath;
        return;
    }
    const QJsonObject object = doc.object();
    if (object.contains(kDisplayNameKey))
        applyDisplayName(manifestPath, object.value(kDisplayNameKey));
    if (object.contains(kLogoKey))
        applyLogo(configDir, manifestPath, object.value(kLogoKey));
}

QString displayName()
{
    return state().displayName;
}

QString defaultDisplayName()
{
    return kDefaultDisplayName;
}

QIcon appIcon()
{
    State &s = state();
    if (!s.iconResolved) {
        s.iconResolved = true;
        s.icon = QIcon();
        if (!s.logoPath.isEmpty()) {
            const QFileInfo info(s.logoPath);
            if (!info.isFile()) {
                qWarning() << "[kylinmemo] Branding: logo 文件不存在，使用默认图标:" << s.logoPath;
            } else {
                // QIcon 对损坏文件不会主动报错，必须真实解码一次才能判断
                // 是否为可用图片（png/svg/ico 等交给 QIcon 引擎处理）。
                const QIcon candidate(info.absoluteFilePath());
                if (candidate.pixmap(QSize(32, 32)).isNull()) {
                    qWarning() << "[kylinmemo] Branding: logo 无法解码为图标，使用默认图标:" << s.logoPath;
                } else {
                    s.icon = candidate;
                    ensureIconCleanupRegistered();
                }
            }
        }
    }
    return s.icon;
}

QIcon defaultAppIcon()
{
    if (!hasGuiApplication())
        return QIcon();
    static const QIcon cached = buildDefaultIcon();
    return cached;
}

QIcon effectiveAppIcon()
{
    const QIcon custom = appIcon();
    if (!custom.isNull()) return custom;
    return defaultAppIcon();
}

QJsonObject webProfile()
{
    QJsonObject profile;
    profile.insert(QStringLiteral("displayName"), displayName());

    QString logoPng;
    const QIcon custom = appIcon();
    if (!custom.isNull() && hasGuiApplication()) {
        // 转成 QImage 后按真实像素尺寸检查，避免 devicePixelRatio > 1 时超尺寸。
        QImage image = custom.pixmap(QSize(64, 64)).toImage();
        if (!image.isNull()) {
            if (image.width() > 64 || image.height() > 64)
                image = image.scaled(QSize(64, 64), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            image = image.convertToFormat(QImage::Format_ARGB32);
            QByteArray pngBytes;
            QBuffer buffer(&pngBytes);
            if (buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG") && !pngBytes.isEmpty())
                logoPng = QString::fromLatin1(pngBytes.toBase64());
        }
    }
    profile.insert(QStringLiteral("logoPng"), logoPng);
    return profile;
}

QString configDirectory()
{
    return state().configDir;
}

QString logoPath()
{
    return state().logoPath;
}

} // namespace Branding
} // namespace kl
