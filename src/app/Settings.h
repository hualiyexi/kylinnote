#pragma once
#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QSettings>
#include "../Common.h"
namespace kl {
class Settings {
public:
    struct PendingInstall {
        bool valid = false;
        QString version, sha256, platform, arch, variant, fileName;
    };
    static Settings& instance();

    // 内置导航入口的可见性；键使用稳定字符串，不持久化 ViewScope 数字。
    enum class SmartListVisibility { Show, Hide, WhenNonEmpty };
    SmartListVisibility smartListVisibility(const QString& key) const;
    void setSmartListVisibility(const QString& key, SmartListVisibility visibility);

    NoteLayer defaultLayer() const;
    void setDefaultLayer(NoteLayer layer);

    bool showCompleted() const;
    void setShowCompleted(bool show);
    bool showDetails() const;
    void setShowDetails(bool show);
    // 桌面小组件（TodayWidget）设备级状态：仅本机设置，不进入数据库或备份。
    bool desktopWidgetOpen() const;
    void setDesktopWidgetOpen(bool open);
    QString desktopWidgetScope() const;
    void setDesktopWidgetScope(const QString& scope);
    bool desktopWidgetShowCompleted() const;
    void setDesktopWidgetShowCompleted(bool show);
    QRect desktopWidgetGeometry() const;
    void setDesktopWidgetGeometry(const QRect& geometry);
    bool sidebarHidden() const;
    void setSidebarHidden(bool hidden);
    int sidebarWidth() const;
    void setSidebarWidth(int width);
    int detailWidth() const;
    void setDetailWidth(int width);
    int calendarWeeks() const;
    void setCalendarWeeks(int weeks);
    // 本机头像偏好：custom（已上传优先，否则产品 Logo）或 black/white/cinnabar/transparent。
    QString avatarChoice() const;
    bool setAvatarChoice(const QString& choice);
    QJsonObject viewPreferences() const;
    bool setViewPreferences(const QJsonObject& preferences);

    // 内网更新（纯 HTTP）：基础地址留空表示禁用检查。
    // 键不存在时（全新安装）返回 defaultUpdateBaseUrl()；
    // 用户显式保存过空串则仍表示禁用。
    static QString defaultUpdateBaseUrl();
    QString updateBaseUrl() const;
    void setUpdateBaseUrl(const QString& url);
    bool updateAutoCheckEnabled() const;
    void setUpdateAutoCheckEnabled(bool enabled);
    bool updateAutoDownloadEnabled() const;
    void setUpdateAutoDownloadEnabled(bool enabled);
    QDateTime lastUpdateCheckAt() const;
    void setLastUpdateCheckAt(const QDateTime& at);
    // 自动弹窗的暂缓截止时刻（UTC，由 appNow() 产生）；无效/过期表示未暂缓。
    QDateTime updatePostponeUntil() const;
    void setUpdatePostponeUntil(const QDateTime& at);
    // 默认自启的一次性初始化标记：仅在成功安装或已安装后落盘，
    // 之后用户关闭自启不会被复活。
    bool autostartInitialized() const;
    void setAutostartInitialized(bool done);
    QString lastUpdateNoticeVersion() const;
    void setLastUpdateNoticeVersion(const QString& version);
    QDate lastUpdateNoticeDate() const;
    void setLastUpdateNoticeDate(const QDate& date);

    // 待安装记录：安装器交接后写入，下次启动按实际版本确认结果。
    PendingInstall pendingInstall() const;
    void setPendingInstall(const PendingInstall& pending);
    void clearPendingInstall();

    void sync();

private:
    Settings();
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;
    QSettings m_store;
};
}  // namespace kl
