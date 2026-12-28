#include "Settings.h"
#include "ProfileAvatarStore.h"
#include <QJsonDocument>
#include <QJsonObject>
namespace kl {
namespace {

bool isSmartListKey(const QString& key) {
    static const QStringList allowed = {
        QStringLiteral("all"), QStringLiteral("today"), QStringLiteral("tomorrow"),
        QStringLiteral("next7days"), QStringLiteral("inbox"),
        QStringLiteral("completed"), QStringLiteral("abandoned"), QStringLiteral("trash")};
    return allowed.contains(key);
}

}  // namespace
Settings::Settings()
    : m_store(QSettings::IniFormat,
              QSettings::UserScope,
              QStringLiteral("kylinmemo"),
              QStringLiteral("kylinmemo")) {
}
Settings& Settings::instance() {
    static Settings settings;
    return settings;
}

Settings::SmartListVisibility Settings::smartListVisibility(const QString& key) const {
    if (!isSmartListKey(key)) return SmartListVisibility::Show;
    const QString value = m_store.value(QStringLiteral("navigation/smartLists/") + key,
                                        QStringLiteral("show")).toString();
    if (value == QLatin1String("hide")) return SmartListVisibility::Hide;
    if (value == QLatin1String("nonempty")) return SmartListVisibility::WhenNonEmpty;
    return SmartListVisibility::Show;
}

void Settings::setSmartListVisibility(const QString& key, SmartListVisibility visibility) {
    if (!isSmartListKey(key)) return;
    QString value = QStringLiteral("show");
    if (visibility == SmartListVisibility::Hide) value = QStringLiteral("hide");
    else if (visibility == SmartListVisibility::WhenNonEmpty) value = QStringLiteral("nonempty");
    m_store.setValue(QStringLiteral("navigation/smartLists/") + key, value);
}

NoteLayer Settings::defaultLayer() const {
#ifdef Q_OS_WIN
    const NoteLayer fallback = NoteLayer::Normal;
#else
    const NoteLayer fallback = NoteLayer::OnDesktop;
#endif
    return layerFromInt(m_store.value(QStringLiteral("ui/defaultLayer"), layerToInt(fallback)).toInt());
}
void Settings::setDefaultLayer(NoteLayer layer) {
    m_store.setValue(QStringLiteral("ui/defaultLayer"), layerToInt(layer));
}
bool Settings::showCompleted() const {
    return m_store.value(QStringLiteral("showCompleted"), false).toBool();
}
void Settings::setShowCompleted(bool show) {
    m_store.setValue(QStringLiteral("showCompleted"), show);
}
bool Settings::desktopWidgetOpen() const {
    return m_store.value(QStringLiteral("desktopWidget/open"), false).toBool();
}
void Settings::setDesktopWidgetOpen(bool open) {
    m_store.setValue(QStringLiteral("desktopWidget/open"), open);
}
QString Settings::desktopWidgetScope() const {
    return m_store.value(QStringLiteral("desktopWidget/scope"), QStringLiteral("today")).toString().trimmed();
}
void Settings::setDesktopWidgetScope(const QString& scope) {
    const QString value = scope.trimmed();
    if (value.isEmpty())
        m_store.remove(QStringLiteral("desktopWidget/scope"));
    else
        m_store.setValue(QStringLiteral("desktopWidget/scope"), value);
}
bool Settings::desktopWidgetShowCompleted() const {
    return m_store.value(QStringLiteral("desktopWidget/showCompleted"), false).toBool();
}
void Settings::setDesktopWidgetShowCompleted(bool show) {
    m_store.setValue(QStringLiteral("desktopWidget/showCompleted"), show);
}
QRect Settings::desktopWidgetGeometry() const {
    const QString text = m_store.value(QStringLiteral("desktopWidget/geometry")).toString().trimmed();
    if (text.isEmpty()) return QRect();
    const QRect geometry = decodeGeometry(text);
    if (!geometry.isValid() || geometry.width() <= 0 || geometry.height() <= 0)
        return QRect();
    return geometry;
}
void Settings::setDesktopWidgetGeometry(const QRect& geometry) {
    if (!geometry.isValid() || geometry.width() <= 0 || geometry.height() <= 0) {
        m_store.remove(QStringLiteral("desktopWidget/geometry"));
        return;
    }
    m_store.setValue(QStringLiteral("desktopWidget/geometry"), encodeGeometry(geometry));
}
bool Settings::showDetails() const {
    return m_store.value(QStringLiteral("showDetails"), false).toBool();
}
void Settings::setShowDetails(bool show) {
    m_store.setValue(QStringLiteral("showDetails"), show);
}
bool Settings::sidebarHidden() const {
    return m_store.value(QStringLiteral("sidebarHidden"), false).toBool();
}
void Settings::setSidebarHidden(bool hidden) {
    m_store.setValue(QStringLiteral("sidebarHidden"), hidden);
}
int Settings::sidebarWidth() const {
    const int width = m_store.value(QStringLiteral("web/sidebarWidth")).toInt();
    return width >= 180 && width <= 420 ? width : 0;
}
void Settings::setSidebarWidth(int width) {
    m_store.setValue(QStringLiteral("web/sidebarWidth"), width);
}
int Settings::detailWidth() const {
    const int width = m_store.value(QStringLiteral("web/detailWidth")).toInt();
    return width >= 326 && width <= 640 ? width : 0;
}
void Settings::setDetailWidth(int width) {
    m_store.setValue(QStringLiteral("web/detailWidth"), width);
}
int Settings::calendarWeeks() const {
    const int weeks = m_store.value(QStringLiteral("calendarWeeks"), 5).toInt();
    return weeks >= 4 && weeks <= 6 ? weeks : 5;
}
void Settings::setCalendarWeeks(int weeks) {
    if (weeks < 4 || weeks > 6) return;
    m_store.setValue(QStringLiteral("calendarWeeks"), weeks);
}
QString Settings::avatarChoice() const {
    const QString choice = m_store.value(QStringLiteral("profile/avatarChoice"), profileavatar::defaultChoice()).toString();
    return profileavatar::isValidChoice(choice) ? choice : profileavatar::defaultChoice();
}
bool Settings::setAvatarChoice(const QString& choice) {
    if (!profileavatar::isValidChoice(choice)) return false;
    m_store.setValue(QStringLiteral("profile/avatarChoice"), choice);
    return true;
}
QJsonObject Settings::viewPreferences() const {
    return QJsonDocument::fromJson(m_store.value(QStringLiteral("web/views")).toByteArray()).object();
}
bool Settings::setViewPreferences(const QJsonObject& preferences) {
    m_store.setValue(QStringLiteral("web/views"), QJsonDocument(preferences).toJson(QJsonDocument::Compact));
    m_store.sync();
    return m_store.status() == QSettings::NoError;
}
QString Settings::defaultUpdateBaseUrl() {
    return QStringLiteral("http://143.147.10.31:11924");
}
QString Settings::updateBaseUrl() const {
    // 只有键不存在时才回退默认服务器；显式保存的空串仍表示禁用。
    if (!m_store.contains(QStringLiteral("updates/baseUrl")))
        return defaultUpdateBaseUrl();
    return m_store.value(QStringLiteral("updates/baseUrl")).toString().trimmed();
}
void Settings::setUpdateBaseUrl(const QString& url) {
    m_store.setValue(QStringLiteral("updates/baseUrl"), QString(url).trimmed());
}
bool Settings::updateAutoCheckEnabled() const {
    return m_store.value(QStringLiteral("updates/autoCheck"), true).toBool();
}
void Settings::setUpdateAutoCheckEnabled(bool enabled) {
    m_store.setValue(QStringLiteral("updates/autoCheck"), enabled);
}
bool Settings::updateAutoDownloadEnabled() const {
    return m_store.value(QStringLiteral("updates/autoDownload"), false).toBool();
}
void Settings::setUpdateAutoDownloadEnabled(bool enabled) {
    m_store.setValue(QStringLiteral("updates/autoDownload"), enabled);
}
QDateTime Settings::lastUpdateCheckAt() const {
    return m_store.value(QStringLiteral("updates/lastCheckAt")).toDateTime();
}
void Settings::setLastUpdateCheckAt(const QDateTime& at) {
    m_store.setValue(QStringLiteral("updates/lastCheckAt"), at);
}
QDateTime Settings::updatePostponeUntil() const {
    return m_store.value(QStringLiteral("updates/postponeUntil")).toDateTime();
}
void Settings::setUpdatePostponeUntil(const QDateTime& at) {
    m_store.setValue(QStringLiteral("updates/postponeUntil"), at);
}
bool Settings::autostartInitialized() const {
    return m_store.value(QStringLiteral("autostart/initialized"), false).toBool();
}
void Settings::setAutostartInitialized(bool done) {
    m_store.setValue(QStringLiteral("autostart/initialized"), done);
}
QString Settings::lastUpdateNoticeVersion() const {
    return m_store.value(QStringLiteral("updates/lastNoticeVersion")).toString();
}
void Settings::setLastUpdateNoticeVersion(const QString& version) {
    m_store.setValue(QStringLiteral("updates/lastNoticeVersion"), version);
}
QDate Settings::lastUpdateNoticeDate() const {
    return m_store.value(QStringLiteral("updates/lastNoticeDate")).toDate();
}
void Settings::setLastUpdateNoticeDate(const QDate& date) {
    m_store.setValue(QStringLiteral("updates/lastNoticeDate"), date);
}
Settings::PendingInstall Settings::pendingInstall() const {
    PendingInstall pending;
    pending.version = m_store.value(QStringLiteral("updates/pending/version")).toString().trimmed();
    if (pending.version.isEmpty()) return PendingInstall();
    pending.sha256 = m_store.value(QStringLiteral("updates/pending/sha256")).toString();
    pending.platform = m_store.value(QStringLiteral("updates/pending/platform")).toString();
    pending.arch = m_store.value(QStringLiteral("updates/pending/arch")).toString();
    pending.variant = m_store.value(QStringLiteral("updates/pending/variant")).toString();
    pending.fileName = m_store.value(QStringLiteral("updates/pending/fileName")).toString();
    pending.valid = true;
    return pending;
}
void Settings::setPendingInstall(const PendingInstall& pending) {
    m_store.setValue(QStringLiteral("updates/pending/version"), pending.version);
    m_store.setValue(QStringLiteral("updates/pending/sha256"), pending.sha256);
    m_store.setValue(QStringLiteral("updates/pending/platform"), pending.platform);
    m_store.setValue(QStringLiteral("updates/pending/arch"), pending.arch);
    m_store.setValue(QStringLiteral("updates/pending/variant"), pending.variant);
    m_store.setValue(QStringLiteral("updates/pending/fileName"), pending.fileName);
}
void Settings::clearPendingInstall() {
    m_store.remove(QStringLiteral("updates/pending"));
}
void Settings::sync() {
    m_store.sync();
}
}  // namespace kl
