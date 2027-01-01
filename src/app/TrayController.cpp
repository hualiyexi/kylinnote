#include "TrayController.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QGuiApplication>
#include <QPainter>
#include "NoteManager.h"
#include "Branding.h"
#include "TrayIconPreference.h"
#include "../ui/AppIcons.h"
#include "../ui/PopupMenu.h"
#include "../ui/design/ThemeManager.h"
namespace kl {
namespace {
// 托盘右键菜单几何（逻辑像素；Qt 5.12.8 实测）。文字起点由局部 QSS 的 ::item padding-left
// 决定，图标由 TrayMenu::paintEvent 按 actionGeometry() 画在同一图标列，两者共用这组常量。
// 原生 QMenu 把动作图标固定画在行左缘且只有 16px（PM_SmallIconSize），无法得到
// “图标距卡片左边 16–18px、图文间距 12px”，因此不给 QAction 挂图标，改由本组件自绘。
constexpr int kTrayPanelInset = 1;    // 卡片边线占用的布局空间
constexpr int kTrayRowMargin = 6;     // 行（悬停底色、分隔线）距卡片两缘
constexpr int kTrayIconSize = 18;     // 图标边长
constexpr int kTrayIconLeft = 17;     // 图标左缘距卡片左边（计划 16–18）
constexpr int kTrayIconTextGap = 12;  // 图标与文字间距
constexpr int kTrayTextLeft = kTrayIconLeft + kTrayIconSize + kTrayIconTextGap;
constexpr int kTrayItemPadLeft = kTrayTextLeft - kTrayPanelInset - kTrayRowMargin;
constexpr int kTrayItemPadRight = 20;  // 右侧呼吸空间
constexpr int kTrayItemPadY = 6;
constexpr int kTrayItemMinHeight = 20;
constexpr int kTraySeparatorMargin = 4;

// 只含几何、不含颜色：颜色继续来自全局 QSS 的 ds:: 语义令牌，主题切换无需重建本样式表。
QString trayMenuStyleSheet() {
    QString sheet = QStringLiteral(
        "QMenu[trayMenu=\"true\"]{padding:%7px %8px;}"
        "QMenu[trayMenu=\"true\"]::item{margin:0 %1px;padding:%2px %3px %2px %4px;min-height:%5px;}"
        "QMenu[trayMenu=\"true\"]::separator{height:1px;margin:%6px %1px;}");
    const int inset = PopupMenu::shadowMargin() + kTrayPanelInset;
    const int values[] = {kTrayRowMargin, kTrayItemPadY, kTrayItemPadRight,
                          kTrayItemPadLeft, kTrayItemMinHeight, kTraySeparatorMargin, inset + 4, inset};
    for (int i = 0; i < 8; ++i)
        sheet.replace(QStringLiteral("%") + QString::number(i + 1), QString::number(values[i]));
    return sheet;
}

// 托盘菜单仍由 QSystemTrayIcon 经 setContextMenu() 弹出；复用 PopupMenu 的圆角和阴影，
// 保留 QMenu 的动作、键盘与鼠标行为。
class TrayMenu final : public PopupMenu {
public:
    explicit TrayMenu(QWidget* parent = nullptr) : PopupMenu(parent) {
        setObjectName(QStringLiteral("TrayMenu"));
        setProperty("trayMenu", true);
        setSeparatorsCollapsible(false);
        setStyleSheet(styleSheet() + trayMenuStyleSheet());
    }

    // 图标名记录在动作属性上，由 paintEvent 自绘；不设置 QAction::icon()。
    QAction* addItem(const QString& iconName, const QString& text) {
        QAction* action = addAction(text);
        action->setProperty("trayIcon", iconName);
        return action;
    }
    QAction* addItem(IconId icon, const QString& text) {
        return addItem(AppIcons::iconName(icon), text);
    }

    static QRect trayIconRect(const QRect& row) {
        // 奇数行高时上多 1px，与 QMenu 文字的垂直居中方式一致。
        return QRect(PopupMenu::shadowMargin() + kTrayIconLeft,
                     row.top() + (row.height() - kTrayIconSize) / 2, kTrayIconSize, kTrayIconSize);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        PopupMenu::paintEvent(event);
        QPainter painter(this);
        ThemeManager& theme = ThemeManager::instance();
        for (QAction* action : actions()) {
            const QString iconName = action->property("trayIcon").toString();
            if (iconName.isEmpty() || !action->isVisible()) continue;
            const QRect row = actionGeometry(action);
            if (row.isEmpty()) continue;
            const ds::ColorToken color = !action->isEnabled()
                ? ds::ColorToken::MenuDisabled
                : action == activeAction() ? ds::ColorToken::Text : ds::ColorToken::TextSecondary;
            // 矢量图标按 painter 变换渲染：高 DPI 下按实际缩放绘制，不拉伸位图。
            AppIcons::paint(&painter, iconName, trayIconRect(row), theme.color(color));
        }
    }
};
}  // namespace
TrayController::TrayController(NoteManager* manager, QObject* parent) : QObject(parent), m_manager(manager) {
    m_tray = new QSystemTrayIcon(TrayIconPreference::icon(), this);
    m_tray->setToolTip(Branding::displayName() + QStringLiteral(" · 我的待办"));
    auto* menu = new TrayMenu;
    m_menu = menu;
    m_menu->setWindowFlags(m_menu->windowFlags() | Qt::WindowStaysOnTopHint);
    QAction* openPanel = menu->addItem(IconId::TaskList, QStringLiteral("打开待办面板"));
    connect(openPanel, &QAction::triggered, this, &TrayController::panelRequested);
    QAction* newTask = menu->addItem(IconId::Add, QStringLiteral("新建任务"));
    connect(newTask, &QAction::triggered, this, &TrayController::newTaskRequested);
    QAction* newNote = menu->addItem(IconId::DesktopNote, QStringLiteral("新建桌面便签"));
    connect(newNote, &QAction::triggered, this, [this]() { m_manager->createNote(); });
    m_menu->addSeparator();
    QAction* showNotes = menu->addItem(QStringLiteral("eye"), QStringLiteral("显示桌面便签"));
    connect(showNotes, &QAction::triggered, m_manager, &NoteManager::showAll);
    QAction* hideNotes = menu->addItem(QStringLiteral("md-tl-fullscreen-exit"), QStringLiteral("隐藏桌面便签"));
    connect(hideNotes, &QAction::triggered, m_manager, &NoteManager::hideAll);
    m_menu->addSeparator();
    QAction* widget = menu->addItem(QStringLiteral("md-tl-fullscreen"), QStringLiteral("桌面小组件"));
    connect(widget, &QAction::triggered, this, &TrayController::todayRequested);
    QAction* stats = menu->addItem(QStringLiteral("statistics"), QStringLiteral("使用统计…"));
    connect(stats, &QAction::triggered, this, &TrayController::statsRequested);
    QAction* backup = menu->addItem(IconId::Backup, QStringLiteral("导出备份…"));
    connect(backup, &QAction::triggered, this, &TrayController::backupRequested);
    QAction* restore = menu->addItem(IconId::Restore, QStringLiteral("覆盖恢复…"));
    connect(restore, &QAction::triggered, this, &TrayController::restoreRequested);
    QAction* update = menu->addItem(QStringLiteral("refresh"), QStringLiteral("检查更新…"));
    connect(update, &QAction::triggered, this, &TrayController::updateRequested);

    // 原生托盘图标外观（opt-in）：复用 PopupMenu 子菜单与 QMenu 原生键盘/勾选行为，
    // 只切换 QSystemTrayIcon 自身的图标并落盘到 tray/iconVariant，不改窗口图标或白标默认值。
    auto* trayIconMenu = new PopupMenu(QStringLiteral("托盘图标"), menu);
    trayIconMenu->setObjectName(QStringLiteral("TrayIconMenu"));
    trayIconMenu->setWindowFlags(trayIconMenu->windowFlags() | Qt::WindowStaysOnTopHint);
    QAction* trayIconEntry = menu->addMenu(trayIconMenu);
    trayIconEntry->setObjectName(QStringLiteral("TrayIconMenuEntry"));
    trayIconEntry->setProperty("trayIcon", QStringLiteral("color"));
    auto* trayIconGroup = new QActionGroup(trayIconMenu);
    trayIconGroup->setExclusive(true);
    const TrayIconPreference::Variant currentTrayVariant = TrayIconPreference::variant();
    const auto addTrayIconOption = [trayIconMenu, trayIconGroup, currentTrayVariant](
                                       TrayIconPreference::Variant variantValue,
                                       const QString& objectName,
                                       const QString& text) {
        QAction* action = trayIconMenu->addAction(text);
        action->setObjectName(objectName);
        action->setCheckable(true);
        action->setChecked(currentTrayVariant == variantValue);
        action->setData(TrayIconPreference::idForVariant(variantValue));
        trayIconGroup->addAction(action);
    };
    addTrayIconOption(TrayIconPreference::Variant::Default,
                      QStringLiteral("TrayIconDefault"), QStringLiteral("默认品牌图标"));
    addTrayIconOption(TrayIconPreference::Variant::Black,
                      QStringLiteral("TrayIconBlack"), QStringLiteral("黑色单色（浅色任务栏）"));
    addTrayIconOption(TrayIconPreference::Variant::White,
                      QStringLiteral("TrayIconWhite"), QStringLiteral("白色单色（深色任务栏）"));
    connect(trayIconGroup, &QActionGroup::triggered, this, [this](QAction* action) {
        const TrayIconPreference::Variant variantValue =
            TrayIconPreference::variantFromId(action->data().toString());
        TrayIconPreference::setVariant(variantValue);
        m_tray->setIcon(TrayIconPreference::icon());
    });

    m_menu->addSeparator();
    QAction* quit = menu->addItem(IconId::Close, QStringLiteral("退出"));
    connect(quit, &QAction::triggered, this, &TrayController::quitRequested);
    m_tray->setContextMenu(m_menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            emit panelRequested();
    });
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this]() {
        if (!m_lastReminderId.isEmpty())
            emit taskRequested(m_lastReminderId);
        else
            emit panelRequested();
    });
    m_retryTimer.setInterval(3000);
    connect(&m_retryTimer, &QTimer::timeout, this, &TrayController::tryShow);
}
TrayController::~TrayController() {
    delete m_menu;
}
void TrayController::show() {
    tryShow();
}
void TrayController::tryShow() {
    if (!QGuiApplication::screens().isEmpty() && QSystemTrayIcon::isSystemTrayAvailable()) {
        m_tray->show();
        m_retryTimer.stop();
    } else if (!m_retryTimer.isActive())
        m_retryTimer.start();
}
void TrayController::notify(const QString& text) {
    m_lastReminderId.clear();
    if (m_tray->isVisible() && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(Branding::displayName(), text, QSystemTrayIcon::Warning, 7000);
}
void TrayController::notifyInfo(const QString& text) {
    m_lastReminderId.clear();
    if (m_tray->isVisible() && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(Branding::displayName(), text, QSystemTrayIcon::Information, 7000);
}
void TrayController::notifyReminder(QString entityId, const QString& title) {
    m_lastReminderId = entityId;
    if (m_tray->isVisible() && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(QStringLiteral("待办提醒"), title, QSystemTrayIcon::Information, 15000);
}
QIcon TrayController::trayIcon() {
    // 应用窗口与提醒弹窗图标：白标自定义图标优先；未配置或失效时回退内置「折纸对勾」蓝底品牌图标
    // （多尺寸、不依赖 qsvgicon）。原生托盘自身的黑白单色选择不改变这里的窗口图标。
    return Branding::effectiveAppIcon();
}
}  // namespace kl
