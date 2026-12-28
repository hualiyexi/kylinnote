#pragma once
#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QSettings>
#include <QString>

#include "Branding.h"
#include "TrayIconData.h"

namespace kl {

// 原生系统托盘图标外观的专用偏好（仅 QSystemTrayIcon 使用，不影响窗口图标、任务栏图标或网站/头像）。
//
// 设计边界：
// - 独立薄偏好，不依赖 Settings 单例 / 数据库 / 备份 / Web 设置接口，也不修改头像偏好；
// - 持久化在 QSettings（组织名/应用名均为 kylinmemo，IniFormat UserScope）的 tray/iconVariant 键，
//   值只能是稳定字符串 ID："default"（默认）、"black"（纯黑单色）、"white"（纯白单色）；
// - 每次读写都新建局部 QSettings，以便 QSettings::setPath 隔离（--data-dir / 单元测试临时目录）立即生效，
//   也不缓存静态 QSettings 对象（Qt 5 QSettings 不可拷贝/移动）。
// - "default" 跟随 Branding::effectiveAppIcon()，因此白标 branding.json 的自定义 logo 仍然优先；
//   "black"/"white" 是用户在原生托盘菜单里显式 opt-in 的单色变体，使用内嵌多尺寸 PNG，
//   不依赖 qsvgicon 插件，浅色/深色任务栏由用户按面板背景自行选择。
namespace TrayIconPreference {

enum class Variant {
    Default,
    Black,
    White,
};

inline QString settingsKey()
{
    return QStringLiteral("tray/iconVariant");
}

inline QString idForVariant(Variant variant)
{
    switch (variant) {
    case Variant::Black:
        return QStringLiteral("black");
    case Variant::White:
        return QStringLiteral("white");
    case Variant::Default:
    default:
        return QStringLiteral("default");
    }
}

inline Variant variantFromId(const QString &id)
{
    const QString value = id.trimmed();
    if (value == QLatin1String("black"))
        return Variant::Black;
    if (value == QLatin1String("white"))
        return Variant::White;
    // 含 "default"、空串与任何未知值都回退默认品牌图标。
    return Variant::Default;
}

namespace detail {

inline QString readStoredId()
{
    QSettings store(QSettings::IniFormat, QSettings::UserScope,
                    QStringLiteral("kylinmemo"), QStringLiteral("kylinmemo"));
    return store.value(settingsKey(), QStringLiteral("default")).toString();
}

inline bool writeStoredId(const QString &id)
{
    QSettings store(QSettings::IniFormat, QSettings::UserScope,
                    QStringLiteral("kylinmemo"), QStringLiteral("kylinmemo"));
    store.setValue(settingsKey(), id);
    store.sync();
    return store.status() == QSettings::NoError;
}

inline bool hasGuiApplication()
{
    return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr;
}

inline QIcon buildMonochromeIcon(const TrayIconDetail::EmbeddedTrayIconPng *entries, int count)
{
    QIcon icon;
    for (int i = 0; i < count; ++i) {
        const QImage image = QImage::fromData(entries[i].data,
                                             static_cast<int>(entries[i].byteSize), "PNG");
        if (image.isNull())
            continue;
        const QPixmap pixmap = QPixmap::fromImage(image);
        if (!pixmap.isNull())
            icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace detail

inline Variant variant()
{
    return variantFromId(detail::readStoredId());
}

inline bool setVariant(Variant variantValue)
{
    return detail::writeStoredId(idForVariant(variantValue));
}

inline QIcon iconForVariant(Variant variantValue)
{
    if (variantValue != Variant::Black && variantValue != Variant::White)
        return Branding::effectiveAppIcon();
    if (!detail::hasGuiApplication())
        return QIcon();

    if (variantValue == Variant::Black) {
        static const QIcon blackIcon = detail::buildMonochromeIcon(
            TrayIconDetail::kTrayBlackIconPngs,
            static_cast<int>(sizeof(TrayIconDetail::kTrayBlackIconPngs) /
                             sizeof(TrayIconDetail::kTrayBlackIconPngs[0])));
        return blackIcon;
    }
    static const QIcon whiteIcon = detail::buildMonochromeIcon(
        TrayIconDetail::kTrayWhiteIconPngs,
        static_cast<int>(sizeof(TrayIconDetail::kTrayWhiteIconPngs) /
                         sizeof(TrayIconDetail::kTrayWhiteIconPngs[0])));
    return whiteIcon;
}

// 当前原生托盘应显示的图标（QSystemTrayIcon 与 TrayController 构造初始化共用）。
// 注意：窗口图标 main.cpp 使用 TrayController::trayIcon()（始终为 Branding::effectiveAppIcon()），
// 不随本偏好变化。
inline QIcon icon()
{
    return iconForVariant(variant());
}

} // namespace TrayIconPreference
} // namespace kl
