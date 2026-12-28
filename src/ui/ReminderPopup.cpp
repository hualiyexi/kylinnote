#include "UiCompat.h"
#include "ReminderPopup.h"
#include <QAction>
#include <QCursor>
#include <QEvent>
#include <QFontMetrics>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QSizePolicy>
#include <QStyle>
#include <QStyleOptionButton>
#include <QToolButton>
#include <QVBoxLayout>
#include "../domain/ViewSpec.h"
#include "../app/Branding.h"
#include "../app/TaskStore.h"
#include "AppIcons.h"
#include "design/ThemeManager.h"
#include "design/TypeSystem.h"
namespace kl {
namespace {
constexpr int kCardWidth = 320;
constexpr int kShadowMargin = 12;
constexpr int kScreenMargin = 24;
constexpr int kHeaderIconWidth = 20;
constexpr int kHeaderMinHeight = 28;
constexpr int kHeaderVerticalPadding = 8;
constexpr int kTitleMinHeight = 34;
constexpr int kTitleVerticalPadding = 12;
constexpr int kActionMinHeight = 36;
constexpr int kActionVerticalPadding = 16;

// 高度以实际字体行高为下限校正，保留原有紧凑尺寸，同时避免中文回退字体或缩放时上下裁切。
int metricHeight(const QFontMetrics& metrics, int minimum, int verticalPadding) {
    return qMax(minimum, metrics.height() + verticalPadding);
}

QString reminderSchedule(const Entity& task, const QString& reminderId) {
    for (const TaskReminder& reminder : task.reminders) {
        if (reminder.id != reminderId || !reminder.triggerAt.isValid()) continue;
        const QDateTime local = toAppTime(reminder.triggerAt);
        const QDate today = toAppTime(appNow()).date();
        QString date;
        if (local.date() == today) date = QStringLiteral("今天");
        else if (local.date() == today.addDays(1)) date = QStringLiteral("明天");
        else date = local.toString(QStringLiteral("M月d日"));
        return date + local.toString(QStringLiteral(" HH:mm"));
    }
    return scheduleLabel(task);
}
}  // namespace

ReminderPopup::ReminderPopup(const Entity& task, QWidget* parent)
    : ReminderPopup(task, QString(), parent) {
}
ReminderPopup::ReminderPopup(const Entity& task, QString reminderId, QWidget* parent)
    : QDialog(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                      | Qt::NoDropShadowWindowHint),
      m_entityId(task.id), m_reminderId(reminderId) {
    if (m_reminderId.isEmpty()) {
        const int primary = primaryReminderIndex(task);
        if (primary >= 0)
            m_reminderId = task.reminders.at(primary).id;
    }
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowTitle(QStringLiteral("待办提醒 · %1").arg(Branding::displayName()));
    setObjectName(QStringLiteral("ReminderPopup"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);
    outer->setSpacing(0);
    m_card = new QWidget(this);
    m_card->setObjectName(QStringLiteral("ReminderCard"));
    m_card->setAttribute(Qt::WA_StyledBackground);
    m_card->setFixedWidth(kCardWidth);
    auto* shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 4);
    m_card->setGraphicsEffect(shadow);
    outer->addWidget(m_card);

    auto* layout = new QVBoxLayout(m_card);
    layout->setContentsMargins(16, 12, 12, 16);
    layout->setSpacing(0);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);
    m_scheduleIcon = new QLabel(m_card);
    m_scheduleIcon->setObjectName(QStringLiteral("ReminderScheduleIcon"));
    m_scheduleIcon->setAlignment(Qt::AlignCenter);
    auto* schedule = new QLabel(reminderSchedule(task, m_reminderId), m_card);
    schedule->setObjectName(QStringLiteral("ReminderSchedule"));
    schedule->setFont(ds::qfont(ds::FontScene::MenuCaption));
    schedule->setTextFormat(Qt::PlainText);
    schedule->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    const int headerHeight = metricHeight(schedule->fontMetrics(), kHeaderMinHeight,
                                          kHeaderVerticalPadding);
    m_scheduleIcon->setFixedSize(kHeaderIconWidth, headerHeight);
    schedule->setMinimumHeight(headerHeight);
    header->addWidget(m_scheduleIcon, 0, Qt::AlignVCenter);
    header->addWidget(schedule, 0, Qt::AlignVCenter);
    header->addStretch();
    m_close = new QToolButton(m_card);
    m_close->setObjectName(QStringLiteral("ReminderDismissButton"));
    m_close->setFixedSize(28, 28);
    m_close->setAccessibleName(QStringLiteral("关闭提醒"));
    m_close->setToolTip(QStringLiteral("关闭提醒，不修改任务状态"));
    m_close->setAutoRaise(true);
    header->addWidget(m_close, 0, Qt::AlignVCenter);
    layout->addLayout(header);

    m_title = new QPushButton(m_card);
    m_title->setObjectName(QStringLiteral("ReminderOpenButton"));
    m_title->setProperty("fullText", task.title);
    m_title->setFlat(true);
    m_title->setCursor(Qt::PointingHandCursor);
    m_title->setFont(ds::qfont(ds::FontScene::Section));
    m_title->setMinimumHeight(metricHeight(m_title->fontMetrics(), kTitleMinHeight,
                                           kTitleVerticalPadding));
    m_title->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_title->setAccessibleName(QStringLiteral("查看任务：%1").arg(task.title));
    m_title->setToolTip(QStringLiteral("%1\n点击查看任务").arg(task.title));
    m_title->installEventFilter(this);
    layout->addWidget(m_title);
    layout->addSpacing(14);

    const QFont actionFont = ds::qfont(ds::FontScene::Body);
    const int actionHeight = metricHeight(QFontMetrics(actionFont), kActionMinHeight,
                                          kActionVerticalPadding);
    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(10);
    auto* done = new QPushButton(QStringLiteral("完成"), m_card);
    done->setObjectName(QStringLiteral("ReminderDoneButton"));
    done->setProperty("primary", true);
    done->setFont(actionFont);
    done->setFixedHeight(actionHeight);
    done->setAccessibleName(QStringLiteral("标记完成"));
    done->setToolTip(QStringLiteral("标记任务完成"));
    buttons->addWidget(done, 1);

    m_snooze = new QToolButton(m_card);
    m_snooze->setObjectName(QStringLiteral("ReminderSnoozeButton"));
    m_snooze->setText(QStringLiteral("稍后提醒"));
    m_snooze->setFont(actionFont);
    m_snooze->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_snooze->setPopupMode(QToolButton::InstantPopup);
    m_snooze->setFixedHeight(actionHeight);
    m_snooze->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_snooze->setAccessibleName(QStringLiteral("稍后提醒"));
    m_snooze->setToolTip(QStringLiteral("选择稍后提醒时间"));
    auto* menu = new QMenu(m_snooze);
    menu->setObjectName(QStringLiteral("ReminderSnoozeMenu"));
    const auto addSnoozeAction = [this, menu](const QString& text, const QString& name, int minutes) {
        QAction* action = menu->addAction(text);
        action->setObjectName(name);
        action->setData(minutes);
        connect(action, &QAction::triggered, this, [this, minutes]() {
            emit snoozeRequested(m_entityId, m_reminderId, minutes);
        });
    };
    addSnoozeAction(QStringLiteral("15 分钟"), QStringLiteral("ReminderSnooze15"), 15);
    addSnoozeAction(QStringLiteral("30 分钟"), QStringLiteral("ReminderSnooze30"), 30);
    addSnoozeAction(QStringLiteral("1 小时"), QStringLiteral("ReminderSnooze60"), 60);
    addSnoozeAction(QStringLiteral("3 小时"), QStringLiteral("ReminderSnooze180"), 180);
    m_snooze->setMenu(menu);
    buttons->addWidget(m_snooze, 1);
    layout->addLayout(buttons);

    connect(done, &QPushButton::clicked, this, [this]() { emit completeRequested(m_entityId); });
    connect(m_title, &QPushButton::clicked, this, [this]() {
        emit openRequested(m_entityId);
        close();
    });
    connect(m_close, &QToolButton::clicked, this, &QDialog::close);
    // 持续提醒在弹窗被明确关闭/处理（含完成、打开任务等关闭路径）时记录本地确认，
    // 只对仍有效的 active 持续任务生效；普通单次提醒与已完成/归档等由 Store 闸门忽略。
    connect(this, &QDialog::finished, this, [this](int) {
        if (!m_reminderId.isEmpty()) TaskStore::acknowledgeActiveReminder(m_reminderId);
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ds::Theme) { applyTheme(); });
    applyTheme();
    adjustSize();
    updateTitleElision();
    positionOnScreen();
}

void ReminderPopup::applyTheme() {
    const auto& theme = ThemeManager::instance();
    const auto color = [&theme](ds::ColorToken token) { return theme.color(token).name(); };
    m_card->setStyleSheet(QStringLiteral(R"QSS(
QWidget#ReminderCard {
    background-color: %1;
    border: 1px solid %2;
    border-radius: 12px;
}
QLabel { background: transparent; border: none; }
QLabel#ReminderSchedule { color: %3; }
QPushButton#ReminderOpenButton {
    color: %4;
    background: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 0 4px;
    text-align: left;
}
QPushButton#ReminderOpenButton:hover { background-color: %5; }
QPushButton#ReminderOpenButton:focus { border-color: %6; }
QPushButton#ReminderDoneButton, QToolButton#ReminderSnoozeButton {
    border-radius: 7px;
    padding: 0 12px;
}
QPushButton#ReminderDoneButton {
    color: %7;
    background-color: %11;
    border: 1px solid %11;
}
QPushButton#ReminderDoneButton:hover, QPushButton#ReminderDoneButton:pressed {
    background-color: %8;
    border-color: %8;
}
QToolButton#ReminderSnoozeButton {
    color: %4;
    background-color: %1;
    border: 1px solid %9;
}
QToolButton#ReminderSnoozeButton:hover { background-color: %10; }
QToolButton#ReminderSnoozeButton:pressed { background-color: %5; }
QToolButton#ReminderSnoozeButton::menu-arrow,
QToolButton#ReminderSnoozeButton::menu-indicator { image: none; width: 0; height: 0; }
QPushButton#ReminderDoneButton:focus, QToolButton#ReminderSnoozeButton:focus { border-color: %6; }
QToolButton#ReminderDismissButton {
    color: %3;
    background: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 0;
}
QToolButton#ReminderDismissButton:hover { color: %4; background-color: %5; }
QToolButton#ReminderDismissButton:focus { border-color: %6; }
)QSS")
        .arg(color(ds::ColorToken::MenuBg))
        .arg(color(ds::ColorToken::Divider))
        .arg(color(ds::ColorToken::TextSecondary))
        .arg(color(ds::ColorToken::Text))
        .arg(color(ds::ColorToken::Hover))
        .arg(color(ds::ColorToken::FocusRing))
        .arg(color(ds::ColorToken::OnPrimary))
        .arg(color(ds::ColorToken::PrimaryHover))
        .arg(color(ds::ColorToken::Border))
        .arg(color(ds::ColorToken::FieldHover))
        .arg(color(ds::ColorToken::Primary)));
    m_scheduleIcon->setPixmap(AppIcons::icon(IconId::Today, ds::ColorToken::Warning, 18).pixmap(18, 18));
    m_close->setIcon(AppIcons::icon(IconId::Close, ds::ColorToken::TextSecondary, 16));
    if (auto* effect = qobject_cast<QGraphicsDropShadowEffect*>(m_card->graphicsEffect())) {
        QColor shadow = theme.color(ds::ColorToken::Text);
        shadow.setAlpha(40);
        effect->setColor(shadow);
    }
    m_card->update();
}

void ReminderPopup::positionOnScreen() {
    QScreen* screen = kl::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect area = screen->availableGeometry();
    const int edgeMargin = kScreenMargin - kShadowMargin;
    const int x = area.right() - width() - edgeMargin + 1;
    const int y = area.bottom() - height() - edgeMargin + 1;
    move(qBound(area.left(), x, qMax(area.left(), area.right() - width() + 1)),
         qBound(area.top(), y, qMax(area.top(), area.bottom() - height() + 1)));
}

void ReminderPopup::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    updateTitleElision();
}

bool ReminderPopup::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_title
        && (event->type() == QEvent::Resize || event->type() == QEvent::FontChange)) {
        updateTitleElision();
    }
    return QDialog::eventFilter(watched, event);
}

void ReminderPopup::updateTitleElision() {
    if (!m_title) return;
    QStyleOptionButton option;
    option.initFrom(m_title);
    option.rect = m_title->rect();
    const QRect contents = m_title->style()->subElementRect(
        QStyle::SE_PushButtonContents, &option, m_title);
    if (contents.width() <= 0) return;
    const QString fullText = m_title->property("fullText").toString();
    m_title->setText(m_title->fontMetrics().elidedText(
        fullText, Qt::ElideRight, contents.width()));
}
}  // namespace kl
