#include "UiCompat.h"
#include "DatePickerPopup.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QTime>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

#include "../Common.h"
#include "../domain/Recurrence.h"
#include "AppIcons.h"
#include "design/ThemeManager.h"
#include "design/TypeSystem.h"

namespace kl {
namespace {

constexpr int kCardWidth = 260;
constexpr int kCardHeight = 540;
constexpr int kScheduleCardHeight = 540;
// 日程弹层自绘阴影：独立透明边距与可见卡片锚点分离，不借用 Legacy 的
// QGraphicsDropShadowEffect。整张圆角 alpha 图做一次可分离高斯模糊。
constexpr int kScheduleShadowMargin = 10;
constexpr int kScheduleShadowOffsetY = 2;
constexpr qreal kScheduleShadowRadius = 12.0;
constexpr qreal kScheduleShadowSigma = 3.0;
constexpr int kScheduleShadowKernelRadius = 8;
constexpr qreal kScheduleShadowPeakAlpha = 0.16;
constexpr int kScheduleScreenEdge = 8;
constexpr int kScheduleAnchorGap = 6;
constexpr int kScheduleTimeListMaxHeight = 210;
constexpr int kScheduleReminderListMaxHeight = 132;
constexpr int kScheduleRecurrenceListMaxHeight = 260;
constexpr int kScheduleMinCardHeight = 160;
constexpr int kShadowMargin = 12;
constexpr int kCalendarCell = 30;

QString durationLabel(int offsetMinutes)
{
    const qint64 absolute = qAbs(static_cast<qint64>(offsetMinutes));
    if (absolute > 0 && absolute % 10080 == 0)
        return QString::number(absolute / 10080) + QStringLiteral("周");
    if (absolute > 0 && absolute % 1440 == 0)
        return QString::number(absolute / 1440) + QStringLiteral("天");
    if (absolute > 0 && absolute % 60 == 0)
        return QString::number(absolute / 60) + QStringLiteral("小时");
    return QString::number(absolute) + QStringLiteral("分钟");
}

QString offsetLabel(int offsetMinutes)
{
    if (!offsetMinutes) return QStringLiteral("准时");
    return offsetMinutes > 0 ? QStringLiteral("提前") + durationLabel(offsetMinutes)
                             : QStringLiteral("延后") + durationLabel(offsetMinutes);
}

QVector<int> reminderPresetOffsets(bool allDay)
{
    if (allDay) return QVector<int>{0, 1440, 2880, 4320, 10080};
    return QVector<int>{0, 5, 15, 30, 60, 1440};
}

QString canonicalRuleKey(const QString& rule)
{
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed)) return QString();
    return recurrence::canonical(parsed);
}

bool parseClockText(const QString& text, QTime* time)
{
    if (!time) return false;
    static const QRegularExpression format(QStringLiteral("^(?:[01][0-9]|2[0-3]):[0-5][0-9]$"));
    const QString trimmed = text.trimmed();
    if (!format.match(trimmed).hasMatch()) return false;
    const QTime value = QTime::fromString(trimmed, QStringLiteral("HH:mm"));
    if (!value.isValid()) return false;
    *time = value;
    return true;
}

QDateTime localWallClock(const QDate& date, const QTime& time)
{
    return date.isValid() && time.isValid()
        ? fromAppTime(QDateTime(date, time)) : QDateTime();
}

QString localPreview(const QDateTime& utc)
{
    return utc.isValid() ? toAppTime(utc).toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QString();
}

QString color(ds::ColorToken token)
{
    return ThemeManager::instance().color(token).name();
}

QIcon quickIcon(int index)
{
    // 今天 / 明天 / 今天 +7 天 / 下个月同日。
    static const char* const kIds[] = {"quick-today", "tomorrow-list",
                                       "quick-nextweek", "quick-nextmonth"};
    if (index < 0 || index >= 4) return QIcon();
    return AppIcons::icon(QString::fromLatin1(kIds[index]),
                          ds::ColorToken::TextSecondary, 20);
}

int configuredFirstDay()
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("kylinmemo"), QStringLiteral("kylinmemo"));
    const int value = settings.value(QStringLiteral("ui/weekFirstDay"), static_cast<int>(Qt::Monday)).toInt();
    return value >= static_cast<int>(Qt::Monday) && value <= static_cast<int>(Qt::Sunday)
        ? value : static_cast<int>(Qt::Monday);
}

void repolish(QWidget* widget)
{
    if (!widget || !widget->style()) return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

void setInputInvalid(QLineEdit* edit, bool invalid, const QString& reason = QString())
{
    edit->setProperty("invalid", invalid);
    edit->setToolTip(invalid ? reason : QString());
    repolish(edit);
}

// 对整张圆角卡片 alpha 图做一次可分离高斯模糊；直边与转角共享同一连续场，
// 不按边/角分区叠加，也不裁剪透明外边距。日程弹层专用，Legacy 仍走原有路径。
QImage blurredScheduleShadowImage(const QSize& size, const QRectF& cardRect,
                                  const QColor& color)
{
    if (size.isEmpty()) return QImage();
    QImage source(size, QImage::Format_ARGB32_Premultiplied);
    source.fill(Qt::transparent);
    {
        QPainter painter(&source);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(cardRect.translated(0.0, kScheduleShadowOffsetY),
                                kScheduleShadowRadius, kScheduleShadowRadius);
    }

    const int width = size.width();
    const int height = size.height();
    QVector<double> input(width * height);
    for (int y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        for (int x = 0; x < width; ++x) input[y * width + x] = qAlpha(row[x]) / 255.0;
    }

    QVector<double> kernel(kScheduleShadowKernelRadius * 2 + 1);
    double sum = 0.0;
    for (int offset = -kScheduleShadowKernelRadius; offset <= kScheduleShadowKernelRadius; ++offset) {
        const double value = std::exp(-(offset * offset)
                                      / (2.0 * kScheduleShadowSigma * kScheduleShadowSigma));
        kernel[offset + kScheduleShadowKernelRadius] = value;
        sum += value;
    }
    for (double& value : kernel) value /= sum;

    QVector<double> temporary(width * height, 0.0);
    QVector<double> output(width * height, 0.0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double value = 0.0;
            for (int k = -kScheduleShadowKernelRadius; k <= kScheduleShadowKernelRadius; ++k) {
                value += input[y * width + qBound(0, x + k, width - 1)]
                    * kernel[k + kScheduleShadowKernelRadius];
            }
            temporary[y * width + x] = value;
        }
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double value = 0.0;
            for (int k = -kScheduleShadowKernelRadius; k <= kScheduleShadowKernelRadius; ++k) {
                value += temporary[qBound(0, y + k, height - 1) * width + x]
                    * kernel[k + kScheduleShadowKernelRadius];
            }
            output[y * width + x] = value;
        }
    }

    QImage shadow(size, QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<QRgb*>(shadow.scanLine(y));
        for (int x = 0; x < width; ++x) {
            QColor pixel(color);
            pixel.setAlphaF(qMin(1.0, qMax(0.0, output[y * width + x] * kScheduleShadowPeakAlpha)));
            row[x] = pixel.rgba();
        }
    }
    return shadow.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QToolButton* makeBackButton(QWidget* parent)
{
    auto* button = new QToolButton(parent);
    button->setObjectName(QStringLiteral("DatePickerNav"));
    button->setProperty("nav", QStringLiteral("back"));
    button->setText(QStringLiteral("‹"));
    button->setFixedSize(28, 28);
    button->setToolTip(QStringLiteral("返回日期"));
    button->setAccessibleName(QStringLiteral("返回日期"));
    return button;
}

} // namespace

DatePickerPopup::DatePickerPopup(QWidget* parent, Mode mode)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
    , m_visibleMonth(toAppTime(appNow()).date())
    , m_scheduleMode(mode == Mode::Schedule)
{
    m_visibleMonth = QDate(m_visibleMonth.year(), m_visibleMonth.month(), 1);
    setObjectName(QStringLiteral("DatePickerPopup"));
    setWindowTitle(m_scheduleMode ? QStringLiteral("日程与提醒") : QStringLiteral("日期选择器"));
    setAccessibleName(m_scheduleMode ? QStringLiteral("日程与提醒") : QStringLiteral("日期选择器"));
    setAttribute(Qt::WA_TranslucentBackground);
    setModal(false);
    setFont(ds::qfont(ds::FontScene::Body));
    m_firstDay = configuredFirstDay();

    buildUi();
    applyTheme();

    const auto buttons = findChildren<QAbstractButton*>();
    for (QAbstractButton* button : buttons) {
        button->setFocusPolicy(Qt::StrongFocus);
        button->installEventFilter(this);
    }

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ds::Theme) { applyTheme(); });
}

void DatePickerPopup::buildUi()
{
    auto* outer = new QVBoxLayout(this);
    outer->setSpacing(0);

    m_card = new QWidget(this);
    m_card->setObjectName(QStringLiteral("DatePickerCard"));
    m_card->setAttribute(Qt::WA_StyledBackground);
    if (m_scheduleMode) {
        outer->setContentsMargins(kScheduleShadowMargin, kScheduleShadowMargin,
                                  kScheduleShadowMargin, kScheduleShadowMargin);
        // 日程弹层内容定高 540，窗口高度可在短屏收缩；透明阴影边距独立于
        // 可见卡片，由 paintEvent 自绘整张圆角高斯阴影。
        outer->setSizeConstraint(QLayout::SetNoConstraint);
        m_card->setFixedWidth(kCardWidth);
        m_card->setMinimumHeight(0);
        m_card->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        outer->addWidget(m_card);
        resize(kCardWidth + 2 * kScheduleShadowMargin,
               kScheduleCardHeight + 2 * kScheduleShadowMargin);
    } else {
        outer->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);
        m_card->setFixedSize(kCardWidth, kCardHeight);
        auto* shadow = new QGraphicsDropShadowEffect(m_card);
        shadow->setBlurRadius(24);
        shadow->setOffset(0, 4);
        m_card->setGraphicsEffect(shadow);
        outer->addWidget(m_card, 0, Qt::AlignCenter);
        setFixedSize(kCardWidth + 2 * kShadowMargin, kCardHeight + 2 * kShadowMargin);
    }

    auto* cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(0);
    m_pages = new QStackedWidget(m_card);
    m_pages->setObjectName(QStringLiteral("DatePickerPages"));
    if (m_scheduleMode) {
        cardLayout->setSizeConstraint(QLayout::SetNoConstraint);
        m_pages->setMinimumHeight(0);
        m_pages->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    cardLayout->addWidget(m_pages, 1);
    m_pages->addWidget(buildMainPage(m_pages));
    m_pages->addWidget(buildTimePage(m_pages));
    m_pages->addWidget(buildReminderPage(m_pages));
    m_pages->addWidget(buildRecurrencePage(m_pages));
    if (m_scheduleMode) {
        for (int index = 0; index < m_pages->count(); ++index) {
            QWidget* page = m_pages->widget(index);
            if (!page) continue;
            page->setMinimumHeight(0);
            page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        }
        m_scheduleMessageLabel = new QLabel(m_card);
        m_scheduleMessageLabel->setObjectName(QStringLiteral("NoteScheduleMessage"));
        m_scheduleMessageLabel->setWordWrap(true);
        m_scheduleMessageLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_scheduleMessageLabel->setAccessibleName(QStringLiteral("日程提示"));
        m_scheduleMessageLabel->hide();
        cardLayout->addWidget(m_scheduleMessageLabel);
    }
}

QWidget* DatePickerPopup::buildMainPage(QWidget* parent)
{
    if (m_scheduleMode) return buildScheduleMainPage(parent);
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerMainPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* segmentHost = new QWidget(page);
    segmentHost->setObjectName(QStringLiteral("DatePickerSegmentHost"));
    segmentHost->setFixedHeight(32);
    auto* segment = new QHBoxLayout(segmentHost);
    segment->setContentsMargins(3, 3, 3, 3);
    segment->setSpacing(2);
    m_dateButton = new QPushButton(QStringLiteral("日期"), segmentHost);
    m_dateButton->setObjectName(QStringLiteral("DatePickerSegment"));
    m_dateButton->setCheckable(true);
    m_dateButton->setChecked(true);
    m_rangeButton = new QPushButton(QStringLiteral("时间段"), segmentHost);
    m_rangeButton->setObjectName(QStringLiteral("DatePickerSegment"));
    m_rangeButton->setCheckable(true);
    // 考据只证明两个入口可见；范围结果的写入/撤销没有实测依据。
    m_rangeButton->setToolTip(QStringLiteral("时间段（KylinMemo 自定）：范围写入与撤销未实现"));
    segment->addWidget(m_dateButton, 1);
    segment->addWidget(m_rangeButton, 1);
    layout->addWidget(segmentHost);

    m_modeStack = new QStackedWidget(page);
    m_modeStack->setObjectName(QStringLiteral("DatePickerModeStack"));
    layout->addWidget(m_modeStack, 1);

    auto* datePage = new QWidget(m_modeStack);
    datePage->setObjectName(QStringLiteral("DatePickerDatePage"));
    auto* dateLayout = new QVBoxLayout(datePage);
    dateLayout->setContentsMargins(0, 0, 0, 0);
    dateLayout->setSpacing(8);

    auto* quickRow = new QHBoxLayout;
    quickRow->setContentsMargins(0, 0, 0, 0);
    quickRow->setSpacing(12);
    quickRow->addStretch();
    const QString quickLabels[] = {
        QStringLiteral("今天"), QStringLiteral("明天"),
        QStringLiteral("7天后"), QStringLiteral("下个月同日")
    };
    for (int i = 0; i < 4; ++i) {
        auto* button = new QToolButton(datePage);
        button->setObjectName(QStringLiteral("DatePickerQuick"));
        button->setProperty("quickIndex", i);
        button->setIconSize(QSize(20, 20));
        button->setFixedSize(40, 32);
        button->setToolTip(i == 3 ? QStringLiteral("下个月同日（月末不足时取最后一天）") : quickLabels[i]);
        button->setAccessibleName(quickLabels[i]);
        connect(button, &QToolButton::clicked, this, [this, i]() {
            selectDate(quickDate(i, toAppTime(appNow()).date()));
        });
        m_quickButtons.append(button);
        quickRow->addWidget(button);
    }
    quickRow->addStretch();
    dateLayout->addLayout(quickRow);

    auto* monthRow = new QHBoxLayout;
    monthRow->setContentsMargins(0, 12, 0, 0);
    monthRow->setSpacing(2);
    m_monthLabel = new QLabel(datePage);
    m_monthLabel->setFixedHeight(28);
    monthRow->addWidget(m_monthLabel);
    monthRow->addStretch();
    auto* previous = new QToolButton(datePage);
    previous->setObjectName(QStringLiteral("DatePickerNav"));
    previous->setText(QStringLiteral("‹"));
    previous->setFixedSize(24, 24);
    previous->setToolTip(QStringLiteral("上一月"));
    previous->setAccessibleName(QStringLiteral("上一月"));
    auto* today = new QToolButton(datePage);
    today->setObjectName(QStringLiteral("DatePickerNav"));
    today->setText(QStringLiteral("○"));
    today->setFixedSize(24, 24);
    today->setToolTip(QStringLiteral("今天"));
    today->setAccessibleName(QStringLiteral("今天"));
    auto* next = new QToolButton(datePage);
    next->setObjectName(QStringLiteral("DatePickerNav"));
    next->setText(QStringLiteral("›"));
    next->setFixedSize(24, 24);
    next->setToolTip(QStringLiteral("下一月"));
    next->setAccessibleName(QStringLiteral("下一月"));
    monthRow->addWidget(previous);
    monthRow->addWidget(today);
    monthRow->addWidget(next);
    dateLayout->addLayout(monthRow);

    auto* weekdays = new QGridLayout;
    weekdays->setContentsMargins(0, 0, 0, 0);
    weekdays->setHorizontalSpacing(4);
    weekdays->setVerticalSpacing(0);
    for (int column = 0; column < 7; ++column) {
        auto* label = new QLabel(datePage);
        label->setProperty("weekday", true);
        label->setAlignment(Qt::AlignCenter);
        label->setFixedSize(kCalendarCell, 20);
        weekdays->addWidget(label, 0, column);
        m_weekdayLabels.append(label);
    }
    dateLayout->addLayout(weekdays);

    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 8, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(0);
    for (int index = 0; index < 42; ++index) {
        auto* button = new QToolButton(datePage);
        button->setObjectName(QStringLiteral("DatePickerDay"));
        button->setCheckable(true);
        button->setFixedSize(kCalendarCell, kCalendarCell);
        grid->addWidget(button, index / 7, index % 7);
        m_dayButtons.append(button);
        connect(button, &QToolButton::clicked, this, [this, button]() {
            selectDate(button->property("date").toDate());
        });
    }
    dateLayout->addLayout(grid);
    dateLayout->addStretch(1);

    auto* entries = new QVBoxLayout;
    entries->setContentsMargins(0, 0, 0, 0);
    entries->setSpacing(2);
    auto makeEntry = [datePage](IconId id, const QString& text) {
        auto* button = new QPushButton(datePage);
        button->setObjectName(QStringLiteral("DatePickerEntry"));
        button->setFixedHeight(32);
        button->setAccessibleName(text);
        auto* row = new QHBoxLayout(button);
        row->setContentsMargins(8, 0, 8, 0);
        row->setSpacing(8);
        auto* icon = new QLabel(button);
        icon->setProperty("iconId", static_cast<int>(id));
        icon->setFixedSize(20, 20);
        icon->setAlignment(Qt::AlignCenter);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* caption = new QLabel(text, button);
        caption->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* chevron = new QLabel(QStringLiteral("›"), button);
        chevron->setProperty("chevron", true);
        chevron->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(icon);
        row->addWidget(caption);
        row->addStretch();
        row->addWidget(chevron);
        return button;
    };
    auto* timeEntry = makeEntry(IconId::Clock, QStringLiteral("时间"));
    auto* reminderEntry = makeEntry(IconId::Reminder, QStringLiteral("提醒"));
    auto* recurrenceEntry = makeEntry(IconId::Repeat, QStringLiteral("重复"));
    entries->addWidget(timeEntry);
    entries->addWidget(reminderEntry);
    entries->addWidget(recurrenceEntry);
    dateLayout->addLayout(entries);
    m_modeStack->addWidget(datePage);

    auto* rangePage = new QWidget(m_modeStack);
    rangePage->setObjectName(QStringLiteral("DatePickerRangePage"));
    auto* rangeLayout = new QVBoxLayout(rangePage);
    rangeLayout->setContentsMargins(12, 12, 12, 12);
    auto* rangeNotice = new QLabel(QStringLiteral("时间段（KylinMemo 自定）\n\n范围写入与撤销未实现"), rangePage);
    rangeNotice->setProperty("muted", true);
    rangeNotice->setAlignment(Qt::AlignCenter);
    rangeNotice->setWordWrap(true);
    rangeLayout->addWidget(rangeNotice);
    m_modeStack->addWidget(rangePage);

    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(8);
    auto* clear = new QPushButton(QStringLiteral("清除"), page);
    clear->setObjectName(QStringLiteral("DatePickerClear"));
    clear->setFixedHeight(32);
    m_okButton = new QPushButton(QStringLiteral("确定"), page);
    m_okButton->setObjectName(QStringLiteral("DatePickerConfirm"));
    m_okButton->setFixedHeight(32);
    actions->addWidget(clear, 1);
    actions->addWidget(m_okButton, 1);
    layout->addLayout(actions);

    connect(m_dateButton, &QPushButton::clicked, this, [this]() { setRangeMode(false); });
    connect(m_rangeButton, &QPushButton::clicked, this, [this]() { setRangeMode(true); });
    connect(previous, &QToolButton::clicked, this, [this]() {
        m_visibleMonth = m_visibleMonth.addMonths(-1);
        updateMonthLabel();
        buildCalendarGrid();
    });
    connect(next, &QToolButton::clicked, this, [this]() {
        m_visibleMonth = m_visibleMonth.addMonths(1);
        updateMonthLabel();
        buildCalendarGrid();
    });
    connect(today, &QToolButton::clicked, this, [this]() { selectDate(toAppTime(appNow()).date()); });
    connect(timeEntry, &QPushButton::clicked, this, &DatePickerPopup::openTimePage);
    connect(reminderEntry, &QPushButton::clicked, this, &DatePickerPopup::openReminderPage);
    connect(recurrenceEntry, &QPushButton::clicked, this, &DatePickerPopup::openRecurrencePage);
    connect(clear, &QPushButton::clicked, this, [this]() {
        m_dateTime = QDateTime();
        m_allDayDate = QDate();
        m_reminder = QDateTime();
        m_recurrence = QStringLiteral("none");
        m_persistentReminder = false;
        m_cleared = true;
        emit cleared();
        reject();
    });
    connect(m_okButton, &QPushButton::clicked, this, &QDialog::accept);

    refreshWeekdayLabels();
    updateMonthLabel();
    buildCalendarGrid();
    return page;
}

QWidget* DatePickerPopup::buildScheduleMainPage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerMainPage"));
    page->setMinimumHeight(0);
    page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto* scroll = new QScrollArea(page);
    scroll->setObjectName(QStringLiteral("NoteScheduleMainScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setMinimumHeight(0);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    scroll->viewport()->setAutoFillBackground(false);
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("NoteScheduleMainContent"));
    content->setAutoFillBackground(false);
    content->setMinimumHeight(0);
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(3);
    scroll->setWidget(content);
    // QScrollArea::setWidget 可能把内容控件变为自动填充；其父链来自便签纸面
    // 调色板，必须在设置内容之后显式恢复透明，否则会盖住卡片底色。
    scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->setAttribute(Qt::WA_TranslucentBackground, true);
    content->setAutoFillBackground(false);
    content->setAttribute(Qt::WA_TranslucentBackground, true);
    QPalette transparentPalette = content->palette();
    transparentPalette.setColor(QPalette::Window, Qt::transparent);
    transparentPalette.setColor(QPalette::Base, Qt::transparent);
    content->setPalette(transparentPalette);
    scroll->viewport()->setPalette(transparentPalette);
    layout->addWidget(scroll, 1);

    auto* segmentHost = new QWidget(content);
    segmentHost->setObjectName(QStringLiteral("DatePickerSegmentHost"));
    segmentHost->setAttribute(Qt::WA_StyledBackground);
    segmentHost->setFixedHeight(32);
    auto* segment = new QHBoxLayout(segmentHost);
    segment->setContentsMargins(3, 3, 3, 3);
    segment->setSpacing(2);
    m_dateButton = new QPushButton(QStringLiteral("日期"), segmentHost);
    m_dateButton->setObjectName(QStringLiteral("DatePickerSegment"));
    m_dateButton->setProperty("segment", QStringLiteral("date"));
    m_dateButton->setCheckable(true);
    m_dateButton->setChecked(true);
    m_dateButton->setAccessibleName(QStringLiteral("日期"));
    m_rangeButton = new QPushButton(QStringLiteral("时间段"), segmentHost);
    m_rangeButton->setObjectName(QStringLiteral("DatePickerSegment"));
    m_rangeButton->setProperty("segment", QStringLiteral("range"));
    m_rangeButton->setCheckable(true);
    m_rangeButton->setAccessibleName(QStringLiteral("时间段"));
    m_rangeButton->setToolTip(QStringLiteral("设置全天或定时范围"));
    segment->addWidget(m_dateButton, 1);
    segment->addWidget(m_rangeButton, 1);
    contentLayout->addWidget(segmentHost);

    auto* datePage = new QWidget(content);
    datePage->setObjectName(QStringLiteral("DatePickerDatePage"));
    auto* dateLayout = new QVBoxLayout(datePage);
    dateLayout->setContentsMargins(0, 0, 0, 0);
    dateLayout->setSpacing(4);

    auto* quickRow = new QHBoxLayout;
    quickRow->setContentsMargins(0, 0, 0, 0);
    quickRow->setSpacing(12);
    quickRow->addStretch();
    const QString quickLabels[] = {
        QStringLiteral("今天"), QStringLiteral("明天"),
        QStringLiteral("7天后"), QStringLiteral("下个月同日")
    };
    for (int i = 0; i < 4; ++i) {
        auto* button = new QToolButton(datePage);
        button->setObjectName(QStringLiteral("DatePickerQuick"));
        button->setProperty("quickIndex", i);
        button->setIconSize(QSize(20, 20));
        button->setFixedSize(40, 32);
        button->setToolTip(i == 3 ? QStringLiteral("下个月同日（月末不足时取最后一天）") : quickLabels[i]);
        button->setAccessibleName(quickLabels[i]);
        connect(button, &QToolButton::clicked, this, [this, i]() {
            clearScheduleMessage();
            selectDate(quickDate(i, toAppTime(appNow()).date()));
        });
        m_quickButtons.append(button);
        quickRow->addWidget(button);
    }
    quickRow->addStretch();
    dateLayout->addLayout(quickRow);

    auto* monthRow = new QHBoxLayout;
    monthRow->setContentsMargins(0, 4, 0, 0);
    monthRow->setSpacing(2);
    m_monthLabel = new QLabel(datePage);
    m_monthLabel->setFixedHeight(28);
    monthRow->addWidget(m_monthLabel);
    monthRow->addStretch();
    auto* previous = new QToolButton(datePage);
    previous->setObjectName(QStringLiteral("DatePickerNav"));
    previous->setProperty("nav", QStringLiteral("previous"));
    previous->setText(QStringLiteral("‹"));
    previous->setFixedSize(24, 24);
    previous->setToolTip(QStringLiteral("上一月"));
    previous->setAccessibleName(QStringLiteral("上一月"));
    auto* today = new QToolButton(datePage);
    today->setObjectName(QStringLiteral("DatePickerNav"));
    today->setProperty("nav", QStringLiteral("today"));
    today->setText(QStringLiteral("○"));
    today->setFixedSize(24, 24);
    today->setToolTip(QStringLiteral("今天"));
    today->setAccessibleName(QStringLiteral("今天"));
    auto* next = new QToolButton(datePage);
    next->setObjectName(QStringLiteral("DatePickerNav"));
    next->setProperty("nav", QStringLiteral("next"));
    next->setText(QStringLiteral("›"));
    next->setFixedSize(24, 24);
    next->setToolTip(QStringLiteral("下一月"));
    next->setAccessibleName(QStringLiteral("下一月"));
    monthRow->addWidget(previous);
    monthRow->addWidget(today);
    monthRow->addWidget(next);
    dateLayout->addLayout(monthRow);

    auto* weekdays = new QGridLayout;
    weekdays->setContentsMargins(0, 0, 0, 0);
    // 留出竖滚动条宽度：固定 30px 网格仍可在收缩后的 viewport 内完整显示。
    weekdays->setHorizontalSpacing(1);
    weekdays->setVerticalSpacing(0);
    for (int column = 0; column < 7; ++column) {
        auto* label = new QLabel(datePage);
        label->setProperty("weekday", true);
        label->setAlignment(Qt::AlignCenter);
        label->setFixedSize(kCalendarCell, 20);
        weekdays->addWidget(label, 0, column);
        m_weekdayLabels.append(label);
    }
    dateLayout->addLayout(weekdays);

    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 4, 0, 0);
    grid->setHorizontalSpacing(1);
    grid->setVerticalSpacing(0);
    for (int index = 0; index < 42; ++index) {
        auto* button = new QToolButton(datePage);
        button->setObjectName(QStringLiteral("DatePickerDay"));
        button->setCheckable(true);
        button->setFixedSize(kCalendarCell, kCalendarCell);
        grid->addWidget(button, index / 7, index % 7);
        m_dayButtons.append(button);
        connect(button, &QToolButton::clicked, this, [this, button]() {
            clearScheduleMessage();
            selectDate(button->property("date").toDate());
        });
    }
    dateLayout->addLayout(grid);
    contentLayout->addWidget(datePage);

    auto* rangePage = new QWidget(content);
    rangePage->setObjectName(QStringLiteral("DatePickerRangePage"));
    m_scheduleRangePanel = rangePage;
    auto* rangeLayout = new QVBoxLayout(rangePage);
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    rangeLayout->setSpacing(2);

    auto makeRangeRow = [this, rangePage, rangeLayout](const QString& caption, const QString& dateObject,
                                          const QString& dateAccessible, QPushButton** dateButton,
                                          const QString& timeObject, const QString& timeAccessible,
                                          QLineEdit** timeEdit, const QString& initialTime) {
        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        auto* label = new QLabel(caption, rangePage);
        label->setFixedWidth(28);
        row->addWidget(label);
        auto* button = new QPushButton(QStringLiteral("选择日期"), rangePage);
        button->setObjectName(dateObject);
        button->setAccessibleName(dateAccessible);
        button->setCheckable(true);
        button->setFixedHeight(28);
        // 竖条出现时由日期按钮吃满/让出剩余宽度，固定宽度的时刻输入框不被裁切。
        button->setMinimumWidth(0);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        row->addWidget(button, 1);
        auto* edit = new QLineEdit(rangePage);
        edit->setObjectName(timeObject);
        edit->setAccessibleName(timeAccessible);
        edit->setMaxLength(5);
        edit->setAlignment(Qt::AlignCenter);
        edit->setFixedWidth(68);
        edit->setFixedHeight(28);
        edit->setText(initialTime);
        row->addWidget(edit);
        *dateButton = button;
        *timeEdit = edit;
        rangeLayout->addLayout(row);
    };
    makeRangeRow(QStringLiteral("开始"), QStringLiteral("NoteScheduleStartDate"), QStringLiteral("开始日期"),
                 &m_rangeStartDateButton, QStringLiteral("NoteScheduleStartTime"), QStringLiteral("开始时间"),
                 &m_rangeStartTimeEdit, m_rangeStartClock);
    makeRangeRow(QStringLiteral("结束"), QStringLiteral("NoteScheduleEndDate"), QStringLiteral("结束日期"),
                 &m_rangeEndDateButton, QStringLiteral("NoteScheduleEndTime"), QStringLiteral("结束时间"),
                 &m_rangeEndTimeEdit, m_rangeEndClock);
    m_rangeAllDayCheck = new QCheckBox(QStringLiteral("全天"), rangePage);
    m_rangeAllDayCheck->setObjectName(QStringLiteral("NoteScheduleAllDay"));
    m_rangeAllDayCheck->setAccessibleName(QStringLiteral("全天"));
    rangeLayout->addWidget(m_rangeAllDayCheck);
    rangePage->hide();
    contentLayout->addWidget(rangePage);

    auto makeEntry = [content](IconId id, const QString& text, const QString& key) {
        auto* button = new QPushButton(content);
        button->setObjectName(QStringLiteral("DatePickerEntry"));
        button->setProperty("entry", key);
        button->setFixedHeight(32);
        button->setAccessibleName(text);
        auto* row = new QHBoxLayout(button);
        row->setContentsMargins(8, 0, 8, 0);
        row->setSpacing(8);
        auto* icon = new QLabel(button);
        icon->setProperty("iconId", static_cast<int>(id));
        icon->setFixedSize(20, 20);
        icon->setAlignment(Qt::AlignCenter);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* caption = new QLabel(text, button);
        caption->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* chevron = new QLabel(QStringLiteral("›"), button);
        chevron->setProperty("chevron", true);
        chevron->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(icon);
        row->addWidget(caption);
        row->addStretch();
        row->addWidget(chevron);
        return button;
    };
    auto* entries = new QVBoxLayout;
    entries->setContentsMargins(0, 0, 0, 0);
    entries->setSpacing(2);
    auto* timeEntry = makeEntry(IconId::Clock, QStringLiteral("时间"), QStringLiteral("time"));
    auto* reminderEntry = makeEntry(IconId::Reminder, QStringLiteral("提醒"), QStringLiteral("reminder"));
    auto* recurrenceEntry = makeEntry(IconId::Repeat, QStringLiteral("重复"), QStringLiteral("recurrence"));
    m_timeEntryButton = timeEntry;
    entries->addWidget(timeEntry);
    entries->addWidget(reminderEntry);
    entries->addWidget(recurrenceEntry);
    contentLayout->addLayout(entries);
    contentLayout->addStretch(1);

    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(8);
    auto* clear = new QPushButton(QStringLiteral("清除"), page);
    clear->setObjectName(QStringLiteral("DatePickerClear"));
    clear->setFixedHeight(32);
    m_okButton = new QPushButton(QStringLiteral("确定"), page);
    m_okButton->setObjectName(QStringLiteral("DatePickerConfirm"));
    m_okButton->setFixedHeight(32);
    actions->addWidget(clear, 1);
    actions->addWidget(m_okButton, 1);
    layout->addLayout(actions);

    connect(m_dateButton, &QPushButton::clicked, this, [this]() { setRangeMode(false); });
    connect(m_rangeButton, &QPushButton::clicked, this, [this]() { setRangeMode(true); });
    connect(previous, &QToolButton::clicked, this, [this]() {
        m_visibleMonth = m_visibleMonth.addMonths(-1);
        updateMonthLabel();
        buildCalendarGrid();
    });
    connect(next, &QToolButton::clicked, this, [this]() {
        m_visibleMonth = m_visibleMonth.addMonths(1);
        updateMonthLabel();
        buildCalendarGrid();
    });
    connect(today, &QToolButton::clicked, this, [this]() {
        clearScheduleMessage();
        selectDate(toAppTime(appNow()).date());
    });
    connect(timeEntry, &QPushButton::clicked, this, &DatePickerPopup::openTimePage);
    connect(reminderEntry, &QPushButton::clicked, this, &DatePickerPopup::openReminderPage);
    connect(recurrenceEntry, &QPushButton::clicked, this, &DatePickerPopup::openRecurrencePage);
    connect(m_rangeStartDateButton, &QPushButton::clicked, this, [this]() {
        m_activeDateTarget = 0;
        clearScheduleMessage();
        syncScheduleUi();
    });
    connect(m_rangeEndDateButton, &QPushButton::clicked, this, [this]() {
        m_activeDateTarget = 1;
        clearScheduleMessage();
        syncScheduleUi();
    });
    connect(m_rangeStartTimeEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (m_scheduleSyncing) return;
        m_rangeStartClock = text;
        m_rangeTimesTouched = true;
        clearScheduleMessage();
        updateScheduleReminderPreview();
    });
    connect(m_rangeEndTimeEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (m_scheduleSyncing) return;
        m_rangeEndClock = text;
        m_rangeTimesTouched = true;
        clearScheduleMessage();
        updateScheduleReminderPreview();
    });
    connect(m_rangeAllDayCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_scheduleSyncing) return;
        setScheduleAllDayMode(checked);
    });
    connect(clear, &QPushButton::clicked, this, [this]() {
        m_cleared = true;
        m_periodMode = false;
        m_periodAllDay = false;
        m_rangeStartDate = QDate();
        m_rangeEndDate = QDate();
        m_rangeStartClock = QStringLiteral("00:00");
        m_rangeEndClock = QStringLiteral("01:00");
        m_activeDateTarget = 0;
        m_rangeTimesTouched = false;
        m_loadedStartOnly = false;
        m_dateTime = QDateTime();
        m_allDayDate = QDate();
        m_reminder = QDateTime();
        m_recurrence = QStringLiteral("none");
        m_persistentReminder = false;
        m_scheduleReminders.clear();
        m_reminderSnapshotValid = false;
        m_recurrenceSnapshotValid = false;
        m_timeSnapshotValid = false;
        clearScheduleMessage();
        syncScheduleUi();
        emit cleared();
        accept();
    });
    connect(m_okButton, &QPushButton::clicked, this, [this]() { accept(); });

    refreshWeekdayLabels();
    updateMonthLabel();
    buildCalendarGrid();
    syncScheduleUi();
    return page;
}

QWidget* DatePickerPopup::buildTimePage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerTimePage"));
    if (m_scheduleMode) {
        page->setMinimumHeight(0);
        page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    }
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* header = new QHBoxLayout;
    auto* back = makeBackButton(page);
    auto* title = new QLabel(QStringLiteral("时间"), page);
    header->addWidget(back);
    header->addWidget(title);
    header->addStretch();
    layout->addLayout(header);

    m_timeList = new QListWidget(page);
    m_timeList->setObjectName(QStringLiteral("DatePickerList"));
    m_timeList->setAccessibleName(QStringLiteral("半小时时间列表"));
    for (int minute = 0; minute < 24 * 60; minute += 30) {
        const QTime time = QTime(0, 0).addSecs(minute * 60);
        auto* item = new QListWidgetItem(time.toString(QStringLiteral("HH:mm")), m_timeList);
        item->setData(Qt::UserRole, minute);
    }
    m_timeEdit = new QLineEdit(page);
    m_timeEdit->setObjectName(QStringLiteral("DatePickerInput"));
    m_timeEdit->setPlaceholderText(QStringLiteral("设置时间"));
    m_timeEdit->setMaxLength(5);
    m_timeEdit->setAccessibleName(QStringLiteral("设置时间"));
    auto* noTime = new QPushButton(QStringLiteral("不指定时间"), page);
    noTime->setObjectName(QStringLiteral("DatePickerNoTime"));
    noTime->setAccessibleName(QStringLiteral("不指定时间"));
    noTime->setToolTip(QStringLiteral("保留日期，移除时刻"));
    if (m_scheduleMode) {
        // 日程时间页：输入优先且紧凑，候选列表限高滚动，短屏由列表自身滚动
        // 而不是撑开固定高度卡片。
        m_timeEdit->setProperty("compact", true);
        m_timeEdit->setFixedHeight(28);
        m_timeEdit->setAlignment(Qt::AlignCenter);
        layout->addWidget(m_timeEdit);
        noTime->setFixedHeight(28);
        layout->addWidget(noTime);
        m_timeList->setProperty("scheduleTimeList", true);
        m_timeList->setMinimumHeight(0);
        m_timeList->setMaximumHeight(kScheduleTimeListMaxHeight);
        m_timeList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        layout->addWidget(m_timeList);
        layout->addStretch(1);
    } else {
        layout->addWidget(m_timeList, 1);
        layout->addWidget(m_timeEdit);
        noTime->setFixedHeight(32);
        layout->addWidget(noTime);
    }

    connect(noTime, &QPushButton::clicked, this, [this]() {
        if (hasTime()) setAllDayDate(selectedDate());
        m_timeList->setCurrentRow(-1);
        m_timeEdit->clear();
        setInputInvalid(m_timeEdit, false);
        if (m_scheduleMode) {
            m_timeSnapshotValid = false;
            clearScheduleMessage();
            syncScheduleUi();
        }
        showMainPage();
    });
    connect(back, &QToolButton::clicked, this, [this]() {
        if (m_scheduleMode && m_timeSnapshotValid) {
            m_dateTime = m_timeSnapshotDateTime;
            m_allDayDate = m_timeSnapshotAllDay;
            m_timeSnapshotValid = false;
            syncScheduleUi();
        }
        clearScheduleMessage();
        showMainPage();
    });
    auto chooseItem = [this](QListWidgetItem* item) {
        if (!item) return;
        const QTime time = QTime(0, 0).addSecs(item->data(Qt::UserRole).toInt() * 60);
        applyTime(time);
        // 子层草稿交互为 KylinMemo 自定；考据未执行选择或保存。
        if (m_scheduleMode) {
            m_timeSnapshotValid = false;
            clearScheduleMessage();
            syncScheduleUi();
        }
        showMainPage();
    };
    connect(m_timeList, &QListWidget::itemClicked, this, chooseItem);
    connect(m_timeList, &QListWidget::itemActivated, this, chooseItem);
    connect(m_timeEdit, &QLineEdit::returnPressed, this, [this]() {
        if (applyCustomTime()) {
            if (m_scheduleMode) {
                m_timeSnapshotValid = false;
                clearScheduleMessage();
                syncScheduleUi();
            }
            showMainPage();
        }
    });
    connect(m_timeEdit, &QLineEdit::textChanged, this, [this]() {
        setInputInvalid(m_timeEdit, false);
        if (m_scheduleMode) clearScheduleMessage();
    });
    return page;
}

QWidget* DatePickerPopup::buildReminderPage(QWidget* parent)
{
    if (m_scheduleMode) return buildScheduleReminderPage(parent);
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerReminderPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* header = new QHBoxLayout;
    auto* back = makeBackButton(page);
    auto* title = new QLabel(QStringLiteral("提醒"), page);
    header->addWidget(back);
    header->addWidget(title);
    header->addStretch();
    layout->addLayout(header);

    m_reminderList = new QListWidget(page);
    m_reminderList->setObjectName(QStringLiteral("DatePickerList"));
    m_reminderList->setAccessibleName(QStringLiteral("提醒选项"));
    const QString labels[] = {
        QStringLiteral("当天（09:00）"), QStringLiteral("提前 1 天（09:00）"),
        QStringLiteral("提前 2 天（09:00）"), QStringLiteral("提前 3 天（09:00）"),
        QStringLiteral("提前 1 周（09:00）"), QStringLiteral("自定义")
    };
    const int offsets[] = {0, -1, -2, -3, -7, 0};
    for (int i = 0; i < 6; ++i) {
        auto* item = new QListWidgetItem(labels[i], m_reminderList);
        item->setData(Qt::UserRole, offsets[i]);
    }
    layout->addWidget(m_reminderList, 1);

    m_customReminderEdit = new QLineEdit(page);
    m_customReminderEdit->setObjectName(QStringLiteral("DatePickerInput"));
    m_customReminderEdit->setPlaceholderText(QStringLiteral("yyyy-MM-dd HH:mm"));
    m_customReminderEdit->setAccessibleName(QStringLiteral("自定义提醒时间"));
    m_customReminderEdit->hide();
    layout->addWidget(m_customReminderEdit);
    m_persistentCheck = new QCheckBox(QStringLiteral("持续提醒"), page);
    m_persistentCheck->setObjectName(QStringLiteral("DatePickerCheck"));
    layout->addWidget(m_persistentCheck);

    auto* actions = new QHBoxLayout;
    auto* cancel = new QPushButton(QStringLiteral("取消"), page);
    cancel->setObjectName(QStringLiteral("DatePickerClear"));
    cancel->setFixedHeight(30);
    auto* confirm = new QPushButton(QStringLiteral("确定"), page);
    confirm->setObjectName(QStringLiteral("DatePickerConfirm"));
    confirm->setFixedHeight(30);
    actions->addWidget(cancel, 1);
    actions->addWidget(confirm, 1);
    layout->addLayout(actions);

    connect(back, &QToolButton::clicked, this, &DatePickerPopup::showMainPage);
    connect(cancel, &QPushButton::clicked, this, &DatePickerPopup::showMainPage);
    connect(confirm, &QPushButton::clicked, this, [this]() {
        if (applyReminder()) showMainPage();
    });
    connect(m_reminderList, &QListWidget::currentRowChanged, this, [this](int row) {
        m_customReminderEdit->setVisible(row == 5);
        if (row == 5) m_customReminderEdit->setFocus();
    });
    connect(m_customReminderEdit, &QLineEdit::returnPressed, this, [this]() {
        if (applyReminder()) showMainPage();
    });
    connect(m_customReminderEdit, &QLineEdit::textChanged, this,
            [this]() { setInputInvalid(m_customReminderEdit, false); });
    return page;
}

QWidget* DatePickerPopup::buildScheduleReminderPage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerReminderPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    auto* back = makeBackButton(page);
    auto* title = new QLabel(QStringLiteral("提醒"), page);
    header->addWidget(back);
    header->addWidget(title);
    header->addStretch();
    layout->addLayout(header);

    m_scheduleReminderSummary = new QLabel(QStringLiteral("当前：无提醒"), page);
    m_scheduleReminderSummary->setObjectName(QStringLiteral("NoteScheduleReminderSummary"));
    layout->addWidget(m_scheduleReminderSummary);

    m_scheduleReminderHint = new QLabel(QStringLiteral("可添加多项，确定后随日期一起保存"), page);
    m_scheduleReminderHint->setObjectName(QStringLiteral("NoteScheduleReminderHint"));
    m_scheduleReminderHint->setWordWrap(true);
    layout->addWidget(m_scheduleReminderHint);

    m_scheduleReminderPresetHost = new QWidget(page);
    m_scheduleReminderPresetHost->setObjectName(QStringLiteral("NoteScheduleReminderPresetHost"));
    m_scheduleReminderPresetLayout = new QGridLayout(m_scheduleReminderPresetHost);
    m_scheduleReminderPresetLayout->setContentsMargins(0, 0, 0, 0);
    m_scheduleReminderPresetLayout->setHorizontalSpacing(4);
    m_scheduleReminderPresetLayout->setVerticalSpacing(4);
    layout->addWidget(m_scheduleReminderPresetHost);

    m_scheduleReminderCustomButton = new QPushButton(QStringLiteral("自定义"), page);
    m_scheduleReminderCustomButton->setObjectName(QStringLiteral("NoteScheduleReminderCustom"));
    m_scheduleReminderCustomButton->setAccessibleName(QStringLiteral("自定义提醒"));
    m_scheduleReminderCustomButton->setFixedHeight(28);
    layout->addWidget(m_scheduleReminderCustomButton);

    m_scheduleReminderCustomForm = new QWidget(page);
    m_scheduleReminderCustomForm->setObjectName(QStringLiteral("NoteScheduleReminderCustomForm"));
    auto* formLayout = new QVBoxLayout(m_scheduleReminderCustomForm);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(4);
    auto* fields = new QHBoxLayout;
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(4);
    m_scheduleReminderAmount = new QSpinBox(m_scheduleReminderCustomForm);
    m_scheduleReminderAmount->setObjectName(QStringLiteral("NoteScheduleReminderAmount"));
    m_scheduleReminderAmount->setAccessibleName(QStringLiteral("自定义提前量"));
    m_scheduleReminderAmount->setRange(1, 999);
    m_scheduleReminderAmount->setValue(30);
    m_scheduleReminderAmount->setFixedWidth(58);
    m_scheduleReminderAmount->setFixedHeight(28);
    m_scheduleReminderUnit = new QComboBox(m_scheduleReminderCustomForm);
    m_scheduleReminderUnit->setObjectName(QStringLiteral("NoteScheduleReminderUnit"));
    m_scheduleReminderUnit->setAccessibleName(QStringLiteral("自定义提前单位"));
    m_scheduleReminderUnit->addItem(QStringLiteral("分钟"), 1);
    m_scheduleReminderUnit->addItem(QStringLiteral("小时"), 60);
    m_scheduleReminderUnit->addItem(QStringLiteral("天"), 1440);
    m_scheduleReminderUnit->addItem(QStringLiteral("周"), 10080);
    m_scheduleReminderUnit->setFixedHeight(28);
    m_scheduleReminderAdd = new QPushButton(QStringLiteral("确定"), m_scheduleReminderCustomForm);
    m_scheduleReminderAdd->setObjectName(QStringLiteral("NoteScheduleReminderAdd"));
    m_scheduleReminderAdd->setAccessibleName(QStringLiteral("添加自定义提醒"));
    m_scheduleReminderAdd->setFixedHeight(28);
    m_scheduleReminderCustomCancel = new QPushButton(QStringLiteral("取消"), m_scheduleReminderCustomForm);
    m_scheduleReminderCustomCancel->setObjectName(QStringLiteral("NoteScheduleReminderCustomCancel"));
    m_scheduleReminderCustomCancel->setAccessibleName(QStringLiteral("取消自定义提醒"));
    m_scheduleReminderCustomCancel->setFixedHeight(28);
    fields->addWidget(m_scheduleReminderAmount);
    fields->addWidget(m_scheduleReminderUnit, 1);
    fields->addWidget(m_scheduleReminderAdd);
    fields->addWidget(m_scheduleReminderCustomCancel);
    formLayout->addLayout(fields);
    m_scheduleReminderPreview = new QLabel(m_scheduleReminderCustomForm);
    m_scheduleReminderPreview->setObjectName(QStringLiteral("NoteScheduleReminderPreview"));
    m_scheduleReminderPreview->setWordWrap(true);
    formLayout->addWidget(m_scheduleReminderPreview);
    m_scheduleReminderCustomForm->hide();
    layout->addWidget(m_scheduleReminderCustomForm);

    m_scheduleReminderList = new QListWidget(page);
    m_scheduleReminderList->setObjectName(QStringLiteral("NoteScheduleReminderList"));
    m_scheduleReminderList->setAccessibleName(QStringLiteral("已选提醒"));
    m_scheduleReminderList->setMinimumHeight(0);
    m_scheduleReminderList->setMaximumHeight(kScheduleReminderListMaxHeight);
    m_scheduleReminderList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_scheduleReminderList, 1);

    m_scheduleReminderRemove = new QPushButton(QStringLiteral("删除提醒"), page);
    m_scheduleReminderRemove->setObjectName(QStringLiteral("NoteScheduleReminderRemove"));
    m_scheduleReminderRemove->setAccessibleName(QStringLiteral("删除提醒"));
    m_scheduleReminderRemove->setFixedHeight(28);
    m_scheduleReminderRemove->setEnabled(false);
    layout->addWidget(m_scheduleReminderRemove);

    m_persistentCheck = new QCheckBox(QStringLiteral("持续提醒"), page);
    m_persistentCheck->setObjectName(QStringLiteral("DatePickerCheck"));
    m_persistentCheck->setAccessibleName(QStringLiteral("持续提醒"));
    layout->addWidget(m_persistentCheck);

    auto* actions = new QHBoxLayout;
    auto* cancel = new QPushButton(QStringLiteral("取消"), page);
    cancel->setObjectName(QStringLiteral("DatePickerClear"));
    cancel->setFixedHeight(30);
    auto* confirm = new QPushButton(QStringLiteral("确定"), page);
    confirm->setObjectName(QStringLiteral("DatePickerConfirm"));
    confirm->setFixedHeight(30);
    actions->addWidget(cancel, 1);
    actions->addWidget(confirm, 1);
    layout->addLayout(actions);

    connect(back, &QToolButton::clicked, this, [this]() {
        if (m_scheduleMode) {
            cancelScheduleReminder();
        } else {
            clearScheduleMessage();
            showMainPage();
        }
    });
    connect(cancel, &QPushButton::clicked, this, &DatePickerPopup::cancelScheduleReminder);
    connect(confirm, &QPushButton::clicked, this, &DatePickerPopup::commitScheduleReminder);
    connect(m_scheduleReminderCustomButton, &QPushButton::clicked, this, [this]() {
        if (!m_scheduleReminderCustomForm) return;
        m_scheduleReminderCustomForm->setVisible(true);
        clearScheduleMessage();
        updateScheduleReminderPreview();
        updateSchedulePopupHeight();
        if (m_scheduleReminderAmount) m_scheduleReminderAmount->setFocus();
    });
    connect(m_scheduleReminderCustomCancel, &QPushButton::clicked, this, [this]() {
        if (m_scheduleReminderCustomForm) m_scheduleReminderCustomForm->hide();
        clearScheduleMessage();
        updateSchedulePopupHeight();
    });
    connect(m_scheduleReminderAdd, &QPushButton::clicked, this, [this]() {
        addScheduleCustomReminder();
    });
    connect(m_scheduleReminderAmount, static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged), this,
            [this](int) { updateScheduleReminderPreview(); });
    connect(m_scheduleReminderUnit, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateScheduleReminderPreview(); });
    connect(m_scheduleReminderList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_scheduleReminderRemove) m_scheduleReminderRemove->setEnabled(row >= 0);
    });
    connect(m_scheduleReminderRemove, &QPushButton::clicked, this, [this]() {
        removeSelectedScheduleReminder();
    });
    connect(m_persistentCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_scheduleSyncing) return;
        m_persistentReminder = checked;
        clearScheduleMessage();
    });
    return page;
}

QWidget* DatePickerPopup::buildRecurrencePage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("DatePickerRecurrencePage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* header = new QHBoxLayout;
    auto* back = makeBackButton(page);
    auto* title = new QLabel(QStringLiteral("重复"), page);
    header->addWidget(back);
    header->addWidget(title);
    header->addStretch();
    layout->addLayout(header);

    m_recurrenceList = new QListWidget(page);
    m_recurrenceList->setObjectName(QStringLiteral("DatePickerList"));
    m_recurrenceList->setAccessibleName(QStringLiteral("重复选项"));
    if (m_scheduleMode) {
        m_recurrenceList->setMinimumHeight(0);
        m_recurrenceList->setMaximumHeight(kScheduleRecurrenceListMaxHeight);
        m_recurrenceList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QStringList labels;
    QStringList rules;
    if (m_scheduleMode) {
        labels = QStringList{
            QStringLiteral("不重复"), QStringLiteral("每天"), QStringLiteral("每周"),
            QStringLiteral("每月"), QStringLiteral("每年"), QStringLiteral("每周工作日"),
            QStringLiteral("法定工作日"), QStringLiteral("每周末"), QStringLiteral("法定节假日"),
            QStringLiteral("记忆曲线"), QStringLiteral("自定义")
        };
        rules = QStringList{
            QStringLiteral("none"), QStringLiteral("daily"), QStringLiteral("weekly"),
            QStringLiteral("monthly"), QStringLiteral("yearly"),
            QStringLiteral("RRULE:FREQ=WEEKLY;INTERVAL=1;BYDAY=MO,TU,WE,TH,FR"),
            QStringLiteral("RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY,WEEKEND"),
            QStringLiteral("RRULE:FREQ=WEEKLY;INTERVAL=1;BYDAY=SA,SU"),
            QStringLiteral("RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=OFFICIAL_WORKDAY"),
            QStringLiteral("ERULE:NAME=FORGETTINGCURVE;CYCLE=0"),
            QString()
        };
        m_customRecurrenceRow = 10;
    } else {
        labels = QStringList{
            QStringLiteral("每天"), QStringLiteral("每周"), QStringLiteral("每月"),
            QStringLiteral("每年"), QStringLiteral("工作日"), QStringLiteral("自定义")
        };
        rules = QStringList{
            QStringLiteral("daily"), QStringLiteral("weekly"), QStringLiteral("monthly"),
            QStringLiteral("RRULE:FREQ=YEARLY"),
            QStringLiteral("RRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR"), QString()
        };
        m_customRecurrenceRow = 5;
    }
    // 每年/工作日的 RRULE 仅作为选择结果返回；当前本地引擎是否支持由持久化层校验。
    for (int i = 0; i < labels.size(); ++i) {
        auto* item = new QListWidgetItem(labels.at(i), m_recurrenceList);
        item->setData(Qt::UserRole, rules.at(i));
    }
    layout->addWidget(m_recurrenceList, 1);
    m_customRecurrenceEdit = new QLineEdit(page);
    m_customRecurrenceEdit->setObjectName(QStringLiteral("DatePickerInput"));
    m_customRecurrenceEdit->setPlaceholderText(QStringLiteral("FREQ=DAILY;INTERVAL=1"));
    m_customRecurrenceEdit->setAccessibleName(QStringLiteral("自定义重复规则"));
    m_customRecurrenceEdit->hide();
    layout->addWidget(m_customRecurrenceEdit);
    if (m_scheduleMode) {
        m_scheduleRecurrenceApply = new QPushButton(QStringLiteral("确定"), page);
        m_scheduleRecurrenceApply->setObjectName(QStringLiteral("NoteScheduleRecurrenceApply"));
        m_scheduleRecurrenceApply->setAccessibleName(QStringLiteral("应用自定义重复"));
        m_scheduleRecurrenceApply->setFixedHeight(28);
        m_scheduleRecurrenceApply->hide();
        layout->addWidget(m_scheduleRecurrenceApply);
    }

    connect(back, &QToolButton::clicked, this, [this]() {
        if (m_scheduleMode) {
            cancelScheduleRecurrence();
        } else {
            showMainPage();
        }
    });
    connect(m_recurrenceList, &QListWidget::currentRowChanged, this, [this](int row) {
        const bool custom = row == m_customRecurrenceRow;
        m_customRecurrenceEdit->setVisible(custom);
        if (m_scheduleRecurrenceApply) m_scheduleRecurrenceApply->setVisible(m_scheduleMode && custom);
        if (m_scheduleMode) updateSchedulePopupHeight();
        if (custom) m_customRecurrenceEdit->setFocus();
    });
    auto chooseItem = [this](QListWidgetItem* item) {
        if (!item) return;
        const int row = m_recurrenceList->row(item);
        if (row == m_customRecurrenceRow) {
            m_customRecurrenceEdit->setFocus();
            return;
        }
        m_recurrence = item->data(Qt::UserRole).toString();
        m_cleared = false;
        if (m_scheduleMode) {
            m_recurrenceSnapshotValid = false;
            clearScheduleMessage();
        }
        // 单击返回主层为 KylinMemo 自定草稿交互，不代表已经写入任务。
        showMainPage();
    };
    connect(m_recurrenceList, &QListWidget::itemClicked, this, chooseItem);
    connect(m_recurrenceList, &QListWidget::itemActivated, this, chooseItem);
    auto applyCustom = [this]() {
        if (applyCustomRecurrence()) {
            if (m_scheduleMode) {
                m_recurrenceSnapshotValid = false;
                clearScheduleMessage();
            }
            showMainPage();
        }
    };
    connect(m_customRecurrenceEdit, &QLineEdit::returnPressed, this, applyCustom);
    if (m_scheduleRecurrenceApply) {
        connect(m_scheduleRecurrenceApply, &QPushButton::clicked, this, applyCustom);
    }
    connect(m_customRecurrenceEdit, &QLineEdit::textChanged, this, [this]() {
        setInputInvalid(m_customRecurrenceEdit, false);
        if (m_scheduleMode) clearScheduleMessage();
    });
    return page;
}

void DatePickerPopup::applyTheme()
{
    QString qss = QStringLiteral(R"QSS(
QWidget#DatePickerCard {
    background-color: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 12px;
}
QLabel { color: %TEXT%; background: transparent; }
QLabel[muted="true"], QLabel[weekday="true"], QLabel[chevron="true"] { color: %TEXT_TERTIARY%; }
QWidget#DatePickerSegmentHost { background-color: %FIELD%; border-radius: 10px; }
QPushButton#DatePickerSegment {
    color: %TEXT_SECONDARY%;
    background: transparent;
    border: none;
    border-radius: 7px;
    padding: 3px 8px;
}
QPushButton#DatePickerSegment:checked { color: %TEXT%; background-color: %SURFACE%; }
QPushButton#DatePickerSegment:focus { border: 1px solid %FOCUS_RING%; }
QToolButton#DatePickerQuick, QToolButton#DatePickerNav {
    color: %TEXT_SECONDARY%;
    background: transparent;
    border: 1px solid %SURFACE%;
    border-radius: 6px;
    padding: 0;
}
QToolButton#DatePickerQuick:hover, QToolButton#DatePickerNav:hover { background-color: %HOVER%; }
QToolButton#DatePickerQuick:focus, QToolButton#DatePickerNav:focus { border-color: %FOCUS_RING%; }
QToolButton#DatePickerDay {
    color: %TEXT%;
    background-color: %SURFACE%;
    border: 1px solid %SURFACE%;
    border-radius: 15px;
    padding: 0;
}
QToolButton#DatePickerDay[outsideMonth="true"] { color: %TEXT_TERTIARY%; }
QToolButton#DatePickerDay:hover { background-color: %FIELD_HOVER%; }
QToolButton#DatePickerDay:focus { border-color: %FOCUS_RING%; }
QToolButton#DatePickerDay:checked {
    color: %ON_PRIMARY%;
    background-color: %PRIMARY%;
    border-color: %PRIMARY%;
}
QToolButton#DatePickerDay:checked:hover { background-color: %PRIMARY_HOVER%; }
QToolButton#DatePickerDay:checked:focus { border-color: %FOCUS_RING%; }
QPushButton#DatePickerEntry {
    color: %TEXT%;
    background: transparent;
    border: 1px solid %SURFACE%;
    border-radius: 6px;
    text-align: left;
}
QPushButton#DatePickerEntry:hover { background-color: %HOVER%; }
QPushButton#DatePickerEntry:focus { border-color: %FOCUS_RING%; }
QPushButton#DatePickerClear, QPushButton#DatePickerNoTime {
    color: %TEXT_SECONDARY%;
    background-color: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 4px 8px;
}
QPushButton#DatePickerClear:hover, QPushButton#DatePickerNoTime:hover { background-color: %FIELD_HOVER%; }
QPushButton#DatePickerClear:focus, QPushButton#DatePickerNoTime:focus { border-color: %FOCUS_RING%; }
QPushButton#DatePickerConfirm {
    color: %ON_PRIMARY%;
    background-color: %PRIMARY%;
    border: 1px solid %PRIMARY%;
    border-radius: 6px;
    padding: 4px 8px;
}
QPushButton#DatePickerConfirm:hover { background-color: %PRIMARY_HOVER%; }
QPushButton#DatePickerConfirm:focus { border-color: %FOCUS_RING%; }
QPushButton#DatePickerConfirm:disabled {
    color: %TEXT_TERTIARY%;
    background-color: %FIELD%;
    border-color: %FIELD%;
}
QListWidget#DatePickerList {
    color: %TEXT%;
    background-color: %SURFACE%;
    border: none;
    outline: 0;
}
QListWidget#DatePickerList::item { padding: 5px 8px; border-radius: 6px; }
QListWidget#DatePickerList::item:hover { background-color: %HOVER%; }
QListWidget#DatePickerList::item:selected { color: %TEXT%; background-color: %PRIMARY_SOFT%; }
QListWidget#DatePickerList:focus { border: 1px solid %FOCUS_RING%; }
QListWidget#DatePickerList[scheduleTimeList="true"],
QListWidget#DatePickerList[scheduleTimeList="true"]:focus {
    border: 1px solid %BORDER%;
    border-radius: 6px;
}
QLineEdit#DatePickerInput {
    color: %TEXT%;
    background-color: %FIELD%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 6px 8px;
    selection-background-color: %PRIMARY%;
    selection-color: %ON_PRIMARY%;
}
QLineEdit#DatePickerInput:focus { border-color: %FOCUS_RING%; }
QLineEdit#DatePickerInput[invalid="true"] { border-color: %DANGER%; }
QLineEdit#DatePickerInput[compact="true"] { padding: 2px 6px; }
QCheckBox#DatePickerCheck { color: %TEXT%; background: transparent; spacing: 6px; }
QScrollArea#NoteScheduleMainScroll { background: transparent; border: none; }
QScrollArea#NoteScheduleMainScroll > QWidget { background: transparent; }
QWidget#NoteScheduleMainContent { background: transparent; }
QWidget#NoteScheduleReminderPresetHost, QWidget#NoteScheduleReminderCustomForm { background: transparent; }
QLabel#NoteScheduleReminderHint, QLabel#NoteScheduleReminderPreview { color: %TEXT_TERTIARY%; }
QLabel#NoteScheduleReminderSummary { color: %TEXT_SECONDARY%; }
QLabel#NoteScheduleMessage { color: %DANGER%; }
QPushButton#NoteScheduleStartDate, QPushButton#NoteScheduleEndDate {
    color: %TEXT%;
    background-color: %FIELD%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 4px 8px;
    text-align: left;
}
QPushButton#NoteScheduleStartDate:hover, QPushButton#NoteScheduleEndDate:hover { background-color: %FIELD_HOVER%; }
QPushButton#NoteScheduleStartDate:checked, QPushButton#NoteScheduleEndDate:checked {
    color: %PRIMARY%;
    background-color: %PRIMARY_SOFT%;
    border-color: %PRIMARY%;
}
QPushButton#NoteScheduleStartDate:focus, QPushButton#NoteScheduleEndDate:focus { border-color: %FOCUS_RING%; }
QLineEdit#NoteScheduleStartTime, QLineEdit#NoteScheduleEndTime {
    color: %TEXT%;
    background-color: %FIELD%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 4px 6px;
    selection-background-color: %PRIMARY%;
    selection-color: %ON_PRIMARY%;
}
QLineEdit#NoteScheduleStartTime:focus, QLineEdit#NoteScheduleEndTime:focus { border-color: %FOCUS_RING%; }
QLineEdit#NoteScheduleStartTime:disabled, QLineEdit#NoteScheduleEndTime:disabled { color: %TEXT_TERTIARY%; }
QCheckBox#NoteScheduleAllDay { color: %TEXT%; background: transparent; spacing: 6px; }
QPushButton#NoteScheduleReminderPreset {
    color: %TEXT%;
    background-color: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 4px 6px;
    text-align: left;
}
QPushButton#NoteScheduleReminderPreset:hover { background-color: %HOVER%; }
QPushButton#NoteScheduleReminderPreset:checked {
    color: %PRIMARY%;
    background-color: %PRIMARY_SOFT%;
    border-color: %PRIMARY%;
}
QPushButton#NoteScheduleReminderPreset:focus { border-color: %FOCUS_RING%; }
QPushButton#NoteScheduleReminderCustom, QPushButton#NoteScheduleReminderRemove,
QPushButton#NoteScheduleReminderCustomCancel {
    color: %TEXT_SECONDARY%;
    background-color: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 4px 8px;
}
QPushButton#NoteScheduleReminderCustom:hover, QPushButton#NoteScheduleReminderRemove:hover,
QPushButton#NoteScheduleReminderCustomCancel:hover { background-color: %FIELD_HOVER%; }
QPushButton#NoteScheduleReminderCustom:disabled, QPushButton#NoteScheduleReminderRemove:disabled,
QPushButton#NoteScheduleReminderCustomCancel:disabled { color: %TEXT_TERTIARY%; }
QPushButton#NoteScheduleReminderCustom:focus, QPushButton#NoteScheduleReminderRemove:focus,
QPushButton#NoteScheduleReminderCustomCancel:focus { border-color: %FOCUS_RING%; }
QPushButton#NoteScheduleReminderAdd, QPushButton#NoteScheduleRecurrenceApply {
    color: %ON_PRIMARY%;
    background-color: %PRIMARY%;
    border: 1px solid %PRIMARY%;
    border-radius: 6px;
    padding: 4px 8px;
}
QPushButton#NoteScheduleReminderAdd:hover, QPushButton#NoteScheduleRecurrenceApply:hover { background-color: %PRIMARY_HOVER%; }
QPushButton#NoteScheduleReminderAdd:focus, QPushButton#NoteScheduleRecurrenceApply:focus { border-color: %FOCUS_RING%; }
QListWidget#NoteScheduleReminderList {
    color: %TEXT%;
    background-color: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    outline: 0;
}
QListWidget#NoteScheduleReminderList::item { padding: 4px 6px; border-radius: 5px; }
QListWidget#NoteScheduleReminderList::item:hover { background-color: %HOVER%; }
QListWidget#NoteScheduleReminderList::item:selected { color: %TEXT%; background-color: %PRIMARY_SOFT%; }
QListWidget#NoteScheduleReminderList:focus { border-color: %FOCUS_RING%; }
QSpinBox#NoteScheduleReminderAmount, QComboBox#NoteScheduleReminderUnit {
    color: %TEXT%;
    background-color: %FIELD%;
    border: 1px solid %BORDER%;
    border-radius: 6px;
    padding: 2px 6px;
}
QSpinBox#NoteScheduleReminderAmount:focus, QComboBox#NoteScheduleReminderUnit:focus { border-color: %FOCUS_RING%; }
QComboBox#NoteScheduleReminderUnit::drop-down { border: none; width: 14px; }
)QSS");
    if (m_scheduleMode) {
        // 弹层顶层窗口仍是便签的子窗口，会继承便签窗口的滚动条样式；直接
        // 设置到滚动条自身，确保日程弹层使用主题滚动条而非便签纸面边框色。
        const QString barStyle = QStringLiteral(
            "QScrollBar:vertical { background: transparent; width: 6px; margin: 2px 0; }"
            "QScrollBar::handle:vertical { background: %1; border-radius: 3px; min-height: 28px; }"
            "QScrollBar::handle:vertical:hover { background: %2; }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; width: 0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }"
            "QScrollBar:horizontal { background: transparent; height: 6px; margin: 0 2px; }"
            "QScrollBar::handle:horizontal { background: %1; border-radius: 3px; min-width: 28px; }"
            "QScrollBar::handle:horizontal:hover { background: %2; }"
            "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { height: 0; width: 0; }"
            "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }")
            .arg(color(ds::ColorToken::Scrollbar), color(ds::ColorToken::ScrollbarHover));
        for (QScrollBar* bar : m_card->findChildren<QScrollBar*>()) bar->setStyleSheet(barStyle);
    }
    struct Replacement {
        const char* key;
        ds::ColorToken token;
    };
    const Replacement replacements[] = {
        {"%TEXT%", ds::ColorToken::Text},
        {"%TEXT_SECONDARY%", ds::ColorToken::TextSecondary},
        {"%TEXT_TERTIARY%", ds::ColorToken::TextTertiary},
        {"%ON_PRIMARY%", ds::ColorToken::OnPrimary},
        {"%PRIMARY%", ds::ColorToken::Primary},
        {"%PRIMARY_HOVER%", ds::ColorToken::PrimaryHover},
        {"%PRIMARY_SOFT%", ds::ColorToken::PrimarySoft},
        {"%FOCUS_RING%", ds::ColorToken::FocusRing},
        {"%SURFACE%", ds::ColorToken::Surface},
        {"%BORDER%", ds::ColorToken::Border},
        {"%FIELD%", ds::ColorToken::Field},
        {"%FIELD_HOVER%", ds::ColorToken::FieldHover},
        {"%HOVER%", ds::ColorToken::Hover},
        {"%DANGER%", ds::ColorToken::Danger}
    };
    for (const auto& replacement : replacements)
        qss.replace(QLatin1String(replacement.key), color(replacement.token));
    m_card->setStyleSheet(qss);
    if (m_scheduleMode) {
        m_scheduleShadow = QImage();
        m_scheduleShadowColor = QColor();
        m_scheduleShadowCardRect = QRect();
        m_card->update();
    }
    if (m_scheduleMode) {
        const QString segmentStyle = QStringLiteral(
            "QPushButton { background: transparent; border: 1px solid transparent; border-radius: 7px; padding: 3px 8px; color: %1; }"
            "QPushButton:checked { background: %2; color: %3; }"
            "QPushButton:focus { border-color: %4; }")
            .arg(color(ds::ColorToken::TextSecondary), color(ds::ColorToken::PrimarySoft),
                 color(ds::ColorToken::Primary), color(ds::ColorToken::FocusRing));
        m_dateButton->setStyleSheet(segmentStyle);
        m_rangeButton->setStyleSheet(segmentStyle);
        const QString navStyle = QStringLiteral(
            "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 0; color: %1; }"
            "QToolButton:hover { background: %2; }"
            "QToolButton:focus { border-color: %3; }")
            .arg(color(ds::ColorToken::TextSecondary), color(ds::ColorToken::Hover), color(ds::ColorToken::FocusRing));
        for (auto* button : m_card->findChildren<QToolButton*>(QStringLiteral("DatePickerNav"))) {
            button->setStyleSheet(navStyle);
            const QString nav = button->property("nav").toString();
            if (nav == QStringLiteral("today")) continue;
            const QString icon = (nav == QStringLiteral("previous") || nav == QStringLiteral("back"))
                ? QStringLiteral("chevron-left") : QStringLiteral("chevron-right");
            button->setText(QString());
            button->setIconSize(QSize(14, 14));
            button->setIcon(AppIcons::icon(icon, ds::ColorToken::TextSecondary, 14));
        }
        m_okButton->setStyleSheet(QStringLiteral(
            "QPushButton { background: %1; color: %2; border: 1px solid %1; border-radius: 6px; padding: 4px 8px; }"
            "QPushButton:hover, QPushButton:pressed { background: %3; border-color: %3; }"
            "QPushButton:focus { border-color: %4; }")
            .arg(color(ds::ColorToken::Primary), color(ds::ColorToken::OnPrimary),
                 color(ds::ColorToken::PrimaryHover), color(ds::ColorToken::FocusRing)));
    }

    for (QToolButton* button : m_quickButtons)
        button->setIcon(quickIcon(button->property("quickIndex").toInt()));
    const auto labels = m_card->findChildren<QLabel*>();
    for (QLabel* label : labels) {
        if (!label->property("iconId").isValid()) continue;
        const IconId id = static_cast<IconId>(label->property("iconId").toInt());
        label->setPixmap(AppIcons::icon(id, 16).pixmap(16, 16));
    }
    const auto edits = m_card->findChildren<QLineEdit*>();
    for (QLineEdit* edit : edits) {
        QPalette palette = edit->palette();
        kl::setPlaceholderTextColor(palette, ThemeManager::instance().color(ds::ColorToken::TextTertiary));
        edit->setPalette(palette);
    }
    if (auto* effect = qobject_cast<QGraphicsDropShadowEffect*>(m_card->graphicsEffect())) {
        QColor shadow = ThemeManager::instance().color(ds::ColorToken::Shadow);
        shadow.setAlpha(40);
        effect->setColor(shadow);
    }
    m_card->update();
    if (m_scheduleMode) update();
}

void DatePickerPopup::refreshWeekdayLabels()
{
    const QString names[] = {
        QStringLiteral("一"), QStringLiteral("二"), QStringLiteral("三"), QStringLiteral("四"),
        QStringLiteral("五"), QStringLiteral("六"), QStringLiteral("日")
    };
    for (int column = 0; column < m_weekdayLabels.size(); ++column) {
        const int day = ((m_firstDay - 1 + column) % 7) + 1;
        m_weekdayLabels.at(column)->setText(names[day - 1]);
    }
}

void DatePickerPopup::buildCalendarGrid()
{
    if (m_dayButtons.size() != 42 || !m_visibleMonth.isValid()) return;
    const QDate first(m_visibleMonth.year(), m_visibleMonth.month(), 1);
    const int offset = (7 + first.dayOfWeek() - m_firstDay) % 7;
    const QDate start = first.addDays(-offset);
    QDate selected;
    if (m_scheduleMode) {
        if (m_periodMode) selected = m_activeDateTarget == 0 ? m_rangeStartDate : m_rangeEndDate;
        else if (m_dateTime.isValid()) selected = toAppTime(m_dateTime).date();
        else selected = m_allDayDate;
    } else {
        selected = selectedDate();
    }
    const bool hasSelection = m_scheduleMode ? selected.isValid() : hasDate();
    for (int index = 0; index < 42; ++index) {
        const QDate date = start.addDays(index);
        QToolButton* button = m_dayButtons.at(index);
        button->setText(QString::number(date.day()));
        button->setProperty("date", date);
        button->setProperty("outsideMonth", date.month() != m_visibleMonth.month());
        if (m_scheduleMode) {
            const bool inRange = m_periodMode && m_rangeStartDate.isValid() && m_rangeEndDate.isValid()
                && m_rangeStartDate <= m_rangeEndDate && date >= m_rangeStartDate && date <= m_rangeEndDate;
            button->setProperty("inRange", inRange);
        }
        button->setChecked(hasSelection && date == selected);
        button->setToolTip(date.toString(QStringLiteral("yyyy年M月d日")));
        button->setAccessibleName(date.toString(QStringLiteral("yyyy年M月d日 dddd")));
        repolish(button);
    }
}

void DatePickerPopup::updateMonthLabel()
{
    if (m_monthLabel)
        m_monthLabel->setText(QStringLiteral("%1年%2月").arg(m_visibleMonth.year()).arg(m_visibleMonth.month()));
}

QDate DatePickerPopup::quickDate(int index, const QDate& today)
{
    if (!today.isValid()) return QDate();
    if (index == 0) return today;
    if (index == 1) return today.addDays(1);
    if (index == 2) return today.addDays(7);
    if (index == 3) return today.addMonths(1);
    return QDate();
}

void DatePickerPopup::selectDate(const QDate& date)
{
    if (!date.isValid()) return;
    if (m_scheduleMode) {
        if (m_periodMode) {
            if (m_activeDateTarget == 0) {
                m_rangeStartDate = date;
                if (!m_rangeEndDate.isValid()) m_rangeEndDate = date;
            } else {
                m_rangeEndDate = date;
            }
            m_visibleMonth = QDate(date.year(), date.month(), 1);
            m_rangeTimesTouched = true;
            clearScheduleMessage();
            syncScheduleUi();
            return;
        }
        if (hasTime()) {
            setDateTime(fromAppTime(QDateTime(date, toAppTime(m_dateTime).time())));
        } else {
            setAllDayDate(date);
        }
        clearScheduleMessage();
        syncScheduleUi();
        return;
    }
    if (hasTime()) {
        setDateTime(fromAppTime(QDateTime(date, toAppTime(m_dateTime).time())));
    } else {
        setAllDayDate(date);
    }
}

void DatePickerPopup::setRangeMode(bool range)
{
    if (m_scheduleMode) {
        setScheduleModePeriod(range);
        return;
    }
    m_rangeButton->setChecked(range);
    m_dateButton->setChecked(!range);
    m_modeStack->setCurrentIndex(range ? 1 : 0);
    m_okButton->setEnabled(!range);
}

void DatePickerPopup::showMainPage()
{
    m_pages->setCurrentIndex(0);
    if (m_scheduleMode) updateSchedulePopupHeight();
}

void DatePickerPopup::openTimePage()
{
    if (m_scheduleMode) {
        m_timeSnapshotDateTime = m_dateTime;
        m_timeSnapshotAllDay = m_allDayDate;
        m_timeSnapshotValid = true;
        clearScheduleMessage();
    }
    const QDateTime local = toAppTime(m_dateTime);
    m_timeList->setCurrentRow(-1);
    if (hasTime()) {
        const int minute = local.time().hour() * 60 + local.time().minute();
        if (local.time().second() == 0 && local.time().msec() == 0 && minute % 30 == 0) {
            const int row = minute / 30;
            m_timeList->setCurrentRow(row);
            if (QListWidgetItem* item = m_timeList->item(row)) m_timeList->scrollToItem(item);
        }
        m_timeEdit->setText(local.time().toString(QStringLiteral("HH:mm")));
    } else {
        m_timeEdit->clear();
    }
    setInputInvalid(m_timeEdit, false);
    m_pages->setCurrentIndex(1);
    if (m_scheduleMode) updateSchedulePopupHeight();
    m_timeList->setFocus();
}

void DatePickerPopup::openReminderPage()
{
    if (m_scheduleMode) {
        m_reminderSnapshot = m_scheduleReminders;
        m_continuousSnapshot = m_persistentReminder;
        m_reminderSnapshotValid = true;
        if (m_scheduleReminderCustomForm) m_scheduleReminderCustomForm->hide();
        clearScheduleMessage();
        rebuildScheduleReminderPresets();
        refreshScheduleReminderUi();
        m_pages->setCurrentIndex(2);
        updateSchedulePopupHeight();
        bool focused = false;
        for (QPushButton* button : m_scheduleReminderPresetButtons) {
            if (button && button->isChecked()) { button->setFocus(); focused = true; break; }
        }
        if (!focused && m_scheduleReminderPresetButtons.isEmpty() && m_scheduleReminderCustomButton)
            m_scheduleReminderCustomButton->setFocus();
        else if (!focused && m_scheduleReminderList)
            m_scheduleReminderList->setFocus();
        return;
    }
    int selectedRow = 0;
    const QDateTime local = toAppTime(m_reminder);
    const QTime nine(9, 0);
    if (local.isValid()) {
        selectedRow = 5;
        for (int row = 0; row < 5; ++row) {
            const int offset = m_reminderList->item(row)->data(Qt::UserRole).toInt();
            if (local.date() == selectedDate().addDays(offset) && local.time() == nine) {
                selectedRow = row;
                break;
            }
        }
        if (selectedRow == 5)
            m_customReminderEdit->setText(local.toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        else
            m_customReminderEdit->setText(QDateTime(selectedDate(), nine).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    } else {
        m_customReminderEdit->setText(QDateTime(selectedDate(), nine).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    }
    m_persistentCheck->setChecked(m_persistentReminder);
    setInputInvalid(m_customReminderEdit, false);
    m_reminderList->setCurrentRow(selectedRow);
    m_pages->setCurrentIndex(2);
    if (selectedRow == 5) m_customReminderEdit->setFocus();
    else m_reminderList->setFocus();
}

void DatePickerPopup::openRecurrencePage()
{
    if (m_scheduleMode) {
        m_recurrenceSnapshot = m_recurrence;
        m_recurrenceSnapshotValid = true;
        clearScheduleMessage();
        int row = -1;
        const QString targetKey = canonicalRuleKey(m_recurrence);
        for (int index = 0; index < m_recurrenceList->count(); ++index) {
            if (index == m_customRecurrenceRow) break;
            const QListWidgetItem* item = m_recurrenceList->item(index);
            if (item && canonicalRuleKey(item->data(Qt::UserRole).toString()) == targetKey) {
                row = index;
                break;
            }
        }
        if (row < 0) row = m_customRecurrenceRow;
        if (row == m_customRecurrenceRow) m_customRecurrenceEdit->setText(m_recurrence);
        else m_customRecurrenceEdit->clear();
        setInputInvalid(m_customRecurrenceEdit, false);
        if (m_scheduleRecurrenceApply) m_scheduleRecurrenceApply->setVisible(row == m_customRecurrenceRow);
        m_recurrenceList->setCurrentRow(row);
        m_customRecurrenceEdit->setVisible(row == m_customRecurrenceRow);
        m_pages->setCurrentIndex(3);
        updateSchedulePopupHeight();
        if (row == m_customRecurrenceRow) m_customRecurrenceEdit->setFocus();
        else m_recurrenceList->setFocus();
        return;
    }
    int row = -1;
    for (int index = 0; index < 5; ++index) {
        if (m_recurrenceList->item(index)->data(Qt::UserRole).toString() == m_recurrence) {
            row = index;
            break;
        }
    }
    if (row < 0 && !m_recurrence.isEmpty() && m_recurrence != QLatin1String("none")) row = 5;
    if (row == 5) m_customRecurrenceEdit->setText(m_recurrence);
    setInputInvalid(m_customRecurrenceEdit, false);
    m_recurrenceList->setCurrentRow(row);
    m_pages->setCurrentIndex(3);
    if (row == 5) m_customRecurrenceEdit->setFocus();
    else m_recurrenceList->setFocus();
}

void DatePickerPopup::applyTime(const QTime& time)
{
    if (!time.isValid()) return;
    setDateTime(fromAppTime(QDateTime(selectedDate(), time)));
    m_timeEdit->setText(time.toString(QStringLiteral("HH:mm")));
    setInputInvalid(m_timeEdit, false);
}

bool DatePickerPopup::applyCustomTime()
{
    // 自定义输入的校验与提交方式是 KylinMemo 自定；考据没有执行输入校验。
    static const QRegularExpression format(QStringLiteral("^(?:[01][0-9]|2[0-3]):[0-5][0-9]$"));
    const QString text = m_timeEdit->text().trimmed();
    const QTime time = QTime::fromString(text, QStringLiteral("HH:mm"));
    if (!format.match(text).hasMatch() || !time.isValid()) {
        setInputInvalid(m_timeEdit, true, QStringLiteral("请输入 00:00–23:59 时间"));
        m_timeEdit->setFocus();
        m_timeEdit->selectAll();
        return false;
    }
    applyTime(time);
    return true;
}

bool DatePickerPopup::applyReminder()
{
    const int row = m_reminderList->currentRow();
    if (row < 0) return false;
    if (row < 5) {
        const int offset = m_reminderList->item(row)->data(Qt::UserRole).toInt();
        m_reminder = fromAppTime(QDateTime(selectedDate().addDays(offset), QTime(9, 0)));
    } else {
        // 自定义提醒表单与校验为 KylinMemo 自定；现场研究未进入该深层表单。
        static const QRegularExpression format(
            QStringLiteral("^[0-9]{4}-[0-9]{2}-[0-9]{2} (?:[01][0-9]|2[0-3]):[0-5][0-9]$"));
        const QString text = m_customReminderEdit->text().trimmed();
        const QDateTime local = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm"));
        if (!format.match(text).hasMatch() || !local.isValid()
            || local.toString(QStringLiteral("yyyy-MM-dd HH:mm")) != text) {
            setInputInvalid(m_customReminderEdit, true, QStringLiteral("请输入有效的 yyyy-MM-dd HH:mm"));
            m_customReminderEdit->setFocus();
            m_customReminderEdit->selectAll();
            return false;
        }
        m_reminder = fromAppTime(local);
    }
    m_persistentReminder = m_persistentCheck->isChecked();
    m_cleared = false;
    return true;
}

bool DatePickerPopup::applyCustomRecurrence()
{
    const QString rule = m_customRecurrenceEdit->text().trimmed();
    if (rule.isEmpty()) {
        setInputInvalid(m_customRecurrenceEdit, true, QStringLiteral("请输入重复规则"));
        m_customRecurrenceEdit->setFocus();
        return false;
    }
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed)) {
        setInputInvalid(m_customRecurrenceEdit, true, QStringLiteral("重复规则无效或包含不支持的扩展"));
        m_customRecurrenceEdit->setFocus();
        return false;
    }
    m_recurrence = rule;
    m_cleared = false;
    setInputInvalid(m_customRecurrenceEdit, false);
    return true;
}

QDate DatePickerPopup::selectedDate() const
{
    if (hasTime()) return toAppTime(m_dateTime).date();
    return m_allDayDate.isValid() ? m_allDayDate : toAppTime(appNow()).date();
}

void DatePickerPopup::setDateTime(const QDateTime& dt)
{
    m_dateTime = dt.isValid() ? dt.toUTC() : QDateTime();
    m_allDayDate = QDate();
    if (hasTime()) {
        const QDate date = toAppTime(m_dateTime).date();
        m_visibleMonth = QDate(date.year(), date.month(), 1);
    }
    m_cleared = false;
    updateMonthLabel();
    buildCalendarGrid();
}

void DatePickerPopup::setAllDayDate(const QDate& date)
{
    m_dateTime = QDateTime();
    m_allDayDate = date;
    if (date.isValid()) m_visibleMonth = QDate(date.year(), date.month(), 1);
    m_cleared = false;
    updateMonthLabel();
    buildCalendarGrid();
}

void DatePickerPopup::setHasDate(bool has)
{
    if (!has) setDateTime(QDateTime());
    else if (!hasDate()) setAllDayDate(selectedDate());
    m_cleared = false;
}

void DatePickerPopup::setReminder(const QDateTime& reminder)
{
    m_reminder = reminder.isValid() ? reminder.toUTC() : QDateTime();
    if (!m_reminder.isValid()) m_persistentReminder = false;
    m_cleared = false;
}

void DatePickerPopup::setRecurrence(const QString& rule)
{
    const QString trimmed = rule.trimmed();
    m_recurrence = trimmed.isEmpty() ? QStringLiteral("none") : trimmed;
    m_cleared = false;
}
void DatePickerPopup::setPersistentReminder(bool enabled)
{
    m_persistentReminder = enabled;
    if (m_persistentCheck) m_persistentCheck->setChecked(enabled);
}
bool DatePickerPopup::persistentReminder() const
{
    return m_persistentReminder;
}

QDateTime DatePickerPopup::dateTime() const
{
    return hasTime() ? m_dateTime.toUTC() : QDateTime();
}

QDate DatePickerPopup::allDayDate() const
{
    return m_allDayDate;
}

bool DatePickerPopup::hasDate() const
{
    return hasTime() || m_allDayDate.isValid();
}

bool DatePickerPopup::hasTime() const
{
    return m_dateTime.isValid();
}

QDateTime DatePickerPopup::reminder() const
{
    return m_reminder.isValid() ? m_reminder.toUTC() : QDateTime();
}

QString DatePickerPopup::recurrence() const
{
    return m_recurrence;
}

bool DatePickerPopup::cleared() const
{
    return m_cleared;
}

void DatePickerPopup::setScheduleMessage(const QString& message)
{
    m_scheduleMessageText = message;
    if (!m_scheduleMessageLabel) return;
    m_scheduleMessageLabel->setText(message);
    m_scheduleMessageLabel->setVisible(!message.isEmpty());
    updateSchedulePopupHeight();
}

void DatePickerPopup::clearScheduleMessage()
{
    setScheduleMessage(QString());
}

void DatePickerPopup::setClearedFlag(bool cleared)
{
    m_cleared = cleared;
}

bool DatePickerPopup::parseScheduleClock(const QString& text, QTime* time) const
{
    return parseClockText(text, time);
}

DatePickerPopup::ScheduleAnchorInfo DatePickerPopup::scheduleAnchorInfo() const
{
    ScheduleAnchorInfo info;
    if (m_periodMode) {
        if (m_loadedStartOnly && !m_rangeTimesTouched) {
            const QDateTime local = toAppTime(m_loadedStartAt);
            info.date = local.date();
            info.allDay = false;
            info.utc = m_loadedStartAt.toUTC();
            info.valid = info.utc.isValid();
            return info;
        }
        const QDate date = m_rangeEndDate.isValid() ? m_rangeEndDate : m_rangeStartDate;
        if (!date.isValid()) return info;
        info.date = date;
        if (m_periodAllDay) {
            info.allDay = true;
            info.utc = localWallClock(date, QTime(9, 0));
        } else {
            QTime startTime, endTime;
            const bool startOk = parseClockText(m_rangeStartClock, &startTime);
            const bool endOk = parseClockText(m_rangeEndClock, &endTime);
            const QTime time = endOk ? endTime : (startOk ? startTime : QTime(0, 0));
            info.allDay = false;
            info.utc = localWallClock(date, time);
        }
        info.valid = info.utc.isValid();
        return info;
    }
    if (m_dateTime.isValid()) {
        const QDateTime local = toAppTime(m_dateTime);
        info.valid = true;
        info.allDay = false;
        info.date = local.date();
        info.utc = m_dateTime.toUTC();
        return info;
    }
    if (m_allDayDate.isValid()) {
        info.date = m_allDayDate;
        info.allDay = true;
        info.utc = localWallClock(m_allDayDate, QTime(9, 0));
        info.valid = info.utc.isValid();
        return info;
    }
    return info;
}

QDate DatePickerPopup::scheduleStartDate() const
{
    if (m_periodMode) return m_rangeStartDate;
    if (m_dateTime.isValid()) return toAppTime(m_dateTime).date();
    return m_allDayDate;
}

QDate DatePickerPopup::scheduleEndDate() const
{
    if (m_periodMode) return m_rangeEndDate;
    if (m_dateTime.isValid()) return toAppTime(m_dateTime).date();
    return m_allDayDate;
}

QDateTime DatePickerPopup::scheduleAnchor() const
{
    return scheduleAnchorInfo().utc;
}

QVector<int> DatePickerPopup::scheduleReminderOffsets() const
{
    QVector<int> offsets;
    offsets.reserve(m_scheduleReminders.size());
    for (const ScheduleReminderRow& row : m_scheduleReminders) offsets.append(row.offsetMinutes);
    return offsets;
}

void DatePickerPopup::loadSchedule(const Entity& entity)
{
    if (!m_scheduleMode) return;
    m_cleared = false;
    clearScheduleMessage();
    const QString recurrenceText = entity.recurrence.trimmed();
    m_recurrence = recurrenceText.isEmpty() ? QStringLiteral("none") : recurrenceText;
    m_persistentReminder = entity.continuousReminder;

    const bool rangeAllDay = entity.allDayDate.isValid() && entity.allDayEndDate.isValid();
    m_periodMode = entity.startAt.isValid() || rangeAllDay;
    m_periodAllDay = m_periodMode && entity.allDayDate.isValid();
    m_activeDateTarget = 0;
    m_rangeTimesTouched = false;
    m_loadedStartOnly = false;
    m_loadedStartAt = QDateTime();
    m_rangeStartDate = QDate();
    m_rangeEndDate = QDate();
    m_rangeStartClock = QStringLiteral("00:00");
    m_rangeEndClock = QStringLiteral("01:00");
    m_dateTime = QDateTime();
    m_allDayDate = QDate();
    m_reminder = QDateTime();

    if (m_periodMode) {
        if (m_periodAllDay) {
            m_rangeStartDate = entity.allDayDate;
            m_rangeEndDate = entity.allDayEndDate.isValid() ? entity.allDayEndDate : entity.allDayDate;
            m_rangeStartClock = QStringLiteral("00:00");
            m_rangeEndClock = QStringLiteral("00:00");
        } else {
            const QDateTime startLocal = toAppTime(entity.startAt);
            const QDateTime dueLocal = toAppTime(entity.dueAt);
            if (startLocal.isValid()) {
                m_rangeStartDate = startLocal.date();
                m_rangeStartClock = startLocal.time().toString(QStringLiteral("HH:mm"));
            }
            if (dueLocal.isValid()) {
                m_rangeEndDate = dueLocal.date();
                m_rangeEndClock = dueLocal.time().toString(QStringLiteral("HH:mm"));
            } else if (entity.startAt.isValid() && !entity.dueAt.isValid()) {
                m_loadedStartOnly = true;
                m_loadedStartAt = entity.startAt.toUTC();
                m_rangeEndClock.clear();
            }
        }
    } else if (entity.dueAt.isValid()) {
        m_dateTime = entity.dueAt.toUTC();
        m_allDayDate = QDate();
    } else if (entity.allDayDate.isValid()) {
        m_allDayDate = entity.allDayDate;
        m_dateTime = QDateTime();
    }

    QDateTime initialAnchor;
    if (entity.dueAt.isValid()) initialAnchor = entity.dueAt.toUTC();
    else if (entity.startAt.isValid()) initialAnchor = entity.startAt.toUTC();
    else {
        const QDate anchorDay = entity.allDayEndDate.isValid() ? entity.allDayEndDate : entity.allDayDate;
        if (anchorDay.isValid()) initialAnchor = localWallClock(anchorDay, QTime(9, 0));
    }
    m_baseAnchorUtc = initialAnchor;
    m_baseAnchorValid = initialAnchor.isValid();

    m_scheduleReminders.clear();
    for (const TaskReminder& reminder : entity.reminders) {
        ScheduleReminderRow row;
        row.id = reminder.id;
        row.delivered = reminder.deliveredAt.isValid();
        row.original = reminder;
        row.hasOriginal = true;
        row.triggerAt = reminder.triggerAt.toUTC();
        if (initialAnchor.isValid() && reminder.triggerAt.isValid()) {
            const double minutes = initialAnchor.msecsTo(reminder.triggerAt.toUTC()) / 60000.0;
            const qint64 rounded = qRound64(minutes);
            row.offsetMinutes = rounded > 2147483647LL ? 2147483647
                : (rounded < -2147483647LL ? -2147483647 : static_cast<int>(rounded));
        }
        m_scheduleReminders.append(row);
    }
    m_reminderSnapshotValid = false;
    m_recurrenceSnapshotValid = false;
    m_timeSnapshotValid = false;
    syncScheduleUi();
    if (m_scheduleReminderSummary) {
        rebuildScheduleReminderPresets();
        refreshScheduleReminderUi();
    }
}

bool DatePickerPopup::buildScheduleDraft(NoteScheduleDraft* draft, QString* error) const
{
    if (!draft) return false;
    *draft = NoteScheduleDraft();
    if (error) error->clear();
    if (!m_scheduleMode) {
        if (error) *error = QStringLiteral("日程草稿仅在独立任务模式可用。");
        return false;
    }
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (m_cleared) {
        draft->cleared = true;
        draft->recurrence = QStringLiteral("none");
        return true;
    }

    if (m_periodMode) {
        if (m_periodAllDay) {
            if (!m_rangeStartDate.isValid() || !m_rangeEndDate.isValid())
                return fail(QStringLiteral("请选择完整的开始和结束日期。"));
            if (m_rangeEndDate < m_rangeStartDate)
                return fail(QStringLiteral("开始日期不能晚于结束日期。"));
            draft->allDayDate = m_rangeStartDate;
            draft->allDayEndDate = m_rangeEndDate != m_rangeStartDate ? m_rangeEndDate : QDate();
        } else if (m_loadedStartOnly && !m_rangeTimesTouched) {
            draft->startAt = m_loadedStartAt.toUTC();
            draft->dueAt = QDateTime();
        } else {
            if (!m_rangeStartDate.isValid() || !m_rangeEndDate.isValid())
                return fail(QStringLiteral("请选择完整的开始和结束日期。"));
            QTime startTime, endTime;
            if (!parseClockText(m_rangeStartClock, &startTime)
                || !parseClockText(m_rangeEndClock, &endTime))
                return fail(QStringLiteral("请输入 HH:mm 时间。"));
            const QDateTime start = localWallClock(m_rangeStartDate, startTime);
            const QDateTime due = localWallClock(m_rangeEndDate, endTime);
            if (!start.isValid() || !due.isValid())
                return fail(QStringLiteral("请输入有效的开始和结束时间。"));
            if (start > due) return fail(QStringLiteral("开始时间不能晚于截止时间。"));
            draft->startAt = start.toUTC();
            draft->dueAt = due.toUTC();
        }
    } else if (m_dateTime.isValid()) {
        draft->dueAt = m_dateTime.toUTC();
    } else if (m_allDayDate.isValid()) {
        draft->allDayDate = m_allDayDate;
    }

    QString recurrenceText = m_recurrence.trimmed();
    if (recurrenceText.isEmpty()) recurrenceText = QStringLiteral("none");
    recurrence::Rule parsed;
    if (!recurrence::parse(recurrenceText, &parsed))
        return fail(QStringLiteral("重复规则无效或包含不支持的扩展"));
    if (parsed.kind == recurrence::Kind::None) {
        recurrenceText = QStringLiteral("none");
    } else {
        if (!draft->allDayDate.isValid() && !draft->startAt.isValid() && !draft->dueAt.isValid())
            return fail(QStringLiteral("请先为重复任务指定日期。"));
        if (recurrence::usesCalendar(parsed)) {
            QDate anchorDate = draft->allDayDate;
            if (!anchorDate.isValid()) {
                const QDateTime plan = draft->dueAt.isValid() ? draft->dueAt : draft->startAt;
                if (plan.isValid()) anchorDate = toAppTime(plan).date();
            }
            QString coverageError;
            if (!recurrence::validateDateCoverage(parsed, anchorDate, &coverageError))
                return fail(coverageError.isEmpty()
                                ? QStringLiteral("该日期无法应用节假日相关重复规则。") : coverageError);
        }
    }
    draft->recurrence = recurrenceText;
    draft->continuousReminder = m_persistentReminder;

    const ScheduleAnchorInfo anchor = scheduleAnchorInfo();
    const QDateTime currentAnchor = anchor.utc;
    for (int index = 0; index < m_scheduleReminders.size(); ++index) {
        const ScheduleReminderRow& row = m_scheduleReminders.at(index);
        TaskReminder reminder;
        if (row.hasOriginal) {
            reminder = row.original;
            QDateTime trigger;
            if (!currentAnchor.isValid()) {
                if (!m_baseAnchorValid && row.original.triggerAt.isValid())
                    trigger = row.original.triggerAt.toUTC();
                else
                    return fail(QStringLiteral("提醒需要有效的日期和时间。"));
            } else if (m_baseAnchorValid && currentAnchor == m_baseAnchorUtc.toUTC()) {
                trigger = row.original.triggerAt.toUTC();
            } else {
                trigger = currentAnchor.addSecs(-static_cast<qint64>(row.offsetMinutes) * 60);
            }
            if (!trigger.isValid()) return fail(QStringLiteral("提醒需要有效的日期和时间。"));
            reminder.triggerAt = trigger.toUTC();
        } else {
            if (!currentAnchor.isValid())
                return fail(QStringLiteral("提醒需要有效的日期和时间。"));
            reminder = TaskReminder();
            reminder.triggerAt = currentAnchor.addSecs(-static_cast<qint64>(row.offsetMinutes) * 60).toUTC();
            if (!reminder.triggerAt.isValid())
                return fail(QStringLiteral("提醒需要有效的日期和时间。"));
        }
        reminder.sortOrder = index;
        draft->reminders.append(reminder);
    }
    if (error) error->clear();
    return true;
}

void DatePickerPopup::setScheduleSingleAllDay(const QDate& date)
{
    if (!m_scheduleMode) {
        setAllDayDate(date);
        return;
    }
    m_cleared = false;
    m_periodMode = false;
    m_periodAllDay = false;
    m_loadedStartOnly = false;
    m_rangeTimesTouched = false;
    m_dateTime = QDateTime();
    m_allDayDate = date;
    clearScheduleMessage();
    syncScheduleUi();
}

void DatePickerPopup::setScheduleSingleDateTime(const QDateTime& dueAt)
{
    if (!m_scheduleMode) {
        setDateTime(dueAt);
        return;
    }
    m_cleared = false;
    m_periodMode = false;
    m_periodAllDay = false;
    m_loadedStartOnly = false;
    m_rangeTimesTouched = false;
    m_dateTime = dueAt.isValid() ? dueAt.toUTC() : QDateTime();
    m_allDayDate = QDate();
    clearScheduleMessage();
    syncScheduleUi();
}

void DatePickerPopup::setScheduleAllDayRange(const QDate& start, const QDate& end)
{
    if (!m_scheduleMode) return;
    m_cleared = false;
    m_periodMode = true;
    m_periodAllDay = true;
    m_rangeStartDate = start;
    m_rangeEndDate = end.isValid() ? end : start;
    m_rangeStartClock = QStringLiteral("00:00");
    m_rangeEndClock = QStringLiteral("00:00");
    m_activeDateTarget = 0;
    m_rangeTimesTouched = true;
    m_loadedStartOnly = false;
    m_dateTime = QDateTime();
    m_allDayDate = QDate();
    clearScheduleMessage();
    syncScheduleUi();
}

void DatePickerPopup::setScheduleTimedRange(const QDateTime& startAt, const QDateTime& dueAt)
{
    if (!m_scheduleMode) return;
    m_cleared = false;
    m_periodMode = true;
    m_periodAllDay = false;
    m_activeDateTarget = 0;
    m_rangeTimesTouched = true;
    m_loadedStartOnly = false;
    const QDateTime startLocal = toAppTime(startAt);
    const QDateTime dueLocal = toAppTime(dueAt);
    m_rangeStartDate = startLocal.isValid() ? startLocal.date() : QDate();
    m_rangeStartClock = startLocal.isValid() ? startLocal.time().toString(QStringLiteral("HH:mm"))
                                             : QStringLiteral("00:00");
    m_rangeEndDate = dueLocal.isValid() ? dueLocal.date() : QDate();
    m_rangeEndClock = dueLocal.isValid() ? dueLocal.time().toString(QStringLiteral("HH:mm"))
                                         : QString();
    m_dateTime = QDateTime();
    m_allDayDate = QDate();
    clearScheduleMessage();
    syncScheduleUi();
}

void DatePickerPopup::setScheduleModePeriod(bool period)
{
    if (!m_scheduleMode) return;
    if (m_periodMode == period) {
        syncScheduleUi();
        return;
    }
    clearScheduleMessage();
    m_cleared = false;
    if (period) {
        QDate day = m_dateTime.isValid() ? toAppTime(m_dateTime).date() : m_allDayDate;
        const bool hadDay = day.isValid();
        if (!hadDay) day = toAppTime(appNow()).date();
        m_periodAllDay = hadDay;
        m_rangeStartDate = day;
        m_rangeEndDate = day;
        m_rangeStartClock = QStringLiteral("00:00");
        m_rangeEndClock = m_periodAllDay ? QStringLiteral("00:00") : QStringLiteral("01:00");
        m_periodMode = true;
        m_activeDateTarget = 0;
        m_rangeTimesTouched = false;
        m_loadedStartOnly = false;
    } else {
        const QDate day = m_rangeEndDate.isValid() ? m_rangeEndDate : m_rangeStartDate;
        if (day.isValid()) {
            if (m_periodAllDay) {
                m_allDayDate = day;
                m_dateTime = QDateTime();
            } else {
                QTime endTime;
                if (parseClockText(m_rangeEndClock, &endTime)) {
                    m_dateTime = localWallClock(day, endTime);
                    m_allDayDate = QDate();
                } else {
                    m_allDayDate = day;
                    m_dateTime = QDateTime();
                }
            }
        }
        m_periodMode = false;
        m_periodAllDay = false;
        m_loadedStartOnly = false;
    }
    syncScheduleUi();
}

void DatePickerPopup::setScheduleAllDayMode(bool allDay)
{
    if (!m_scheduleMode) return;
    if (!m_periodMode) {
        QDate day = m_dateTime.isValid() ? toAppTime(m_dateTime).date() : m_allDayDate;
        if (!day.isValid()) day = toAppTime(appNow()).date();
        m_periodMode = true;
        m_rangeStartDate = day;
        m_rangeEndDate = day;
        m_activeDateTarget = 0;
    }
    m_periodAllDay = allDay;
    if (!m_rangeStartDate.isValid()) {
        QDate day = m_dateTime.isValid() ? toAppTime(m_dateTime).date() : m_allDayDate;
        if (!day.isValid()) day = toAppTime(appNow()).date();
        m_rangeStartDate = day;
    }
    if (!m_rangeEndDate.isValid()) m_rangeEndDate = m_rangeStartDate;
    m_rangeStartClock = QStringLiteral("00:00");
    m_rangeEndClock = allDay ? QStringLiteral("00:00") : QStringLiteral("01:00");
    m_rangeTimesTouched = true;
    m_loadedStartOnly = false;
    m_cleared = false;
    clearScheduleMessage();
    syncScheduleUi();
}

void DatePickerPopup::setScheduleReminderOffsets(const QVector<int>& offsets)
{
    if (!m_scheduleMode) return;
    m_scheduleReminders.clear();
    for (const int offset : offsets) {
        ScheduleReminderRow row;
        row.offsetMinutes = offset;
        m_scheduleReminders.append(row);
    }
    if (m_scheduleReminders.isEmpty()) m_persistentReminder = false;
    m_reminderSnapshotValid = false;
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
}

void DatePickerPopup::syncScheduleUi()
{
    if (!m_scheduleMode) return;
    m_scheduleSyncing = true;
    if (m_dateButton) {
        QSignalBlocker blocker(m_dateButton);
        m_dateButton->setChecked(!m_periodMode);
    }
    if (m_rangeButton) {
        QSignalBlocker blocker(m_rangeButton);
        m_rangeButton->setChecked(m_periodMode);
    }
    if (m_scheduleRangePanel) m_scheduleRangePanel->setVisible(m_periodMode);
    if (m_timeEntryButton) m_timeEntryButton->setVisible(!m_periodMode);

    QDate focusDate;
    if (m_periodMode) {
        const QDate activeDate = m_activeDateTarget == 0 ? m_rangeStartDate : m_rangeEndDate;
        focusDate = activeDate.isValid() ? activeDate
            : (m_rangeStartDate.isValid() ? m_rangeStartDate : m_rangeEndDate);
        if (m_rangeStartDateButton) {
            m_rangeStartDateButton->setText(m_rangeStartDate.isValid()
                ? m_rangeStartDate.toString(QStringLiteral("yyyy-MM-dd")) : QStringLiteral("选择日期"));
            m_rangeStartDateButton->setProperty("activeTarget", m_activeDateTarget == 0);
            m_rangeStartDateButton->setChecked(m_activeDateTarget == 0);
        }
        if (m_rangeEndDateButton) {
            m_rangeEndDateButton->setText(m_rangeEndDate.isValid()
                ? m_rangeEndDate.toString(QStringLiteral("yyyy-MM-dd")) : QStringLiteral("选择日期"));
            m_rangeEndDateButton->setProperty("activeTarget", m_activeDateTarget == 1);
            m_rangeEndDateButton->setChecked(m_activeDateTarget == 1);
        }
        if (m_rangeStartTimeEdit) {
            if (m_rangeStartTimeEdit->text() != m_rangeStartClock) m_rangeStartTimeEdit->setText(m_rangeStartClock);
            m_rangeStartTimeEdit->setEnabled(!m_periodAllDay);
        }
        if (m_rangeEndTimeEdit) {
            if (m_rangeEndTimeEdit->text() != m_rangeEndClock) m_rangeEndTimeEdit->setText(m_rangeEndClock);
            m_rangeEndTimeEdit->setEnabled(!m_periodAllDay);
        }
        if (m_rangeAllDayCheck) {
            QSignalBlocker blocker(m_rangeAllDayCheck);
            m_rangeAllDayCheck->setChecked(m_periodAllDay);
        }
    } else {
        if (m_dateTime.isValid()) focusDate = toAppTime(m_dateTime).date();
        else if (m_allDayDate.isValid()) focusDate = m_allDayDate;
    }
    if (focusDate.isValid()) m_visibleMonth = QDate(focusDate.year(), focusDate.month(), 1);
    updateMonthLabel();
    buildCalendarGrid();
    m_scheduleSyncing = false;
    if (m_scheduleReminderSummary) refreshScheduleReminderUi();
}

void DatePickerPopup::rebuildScheduleReminderPresets()
{
    if (!m_scheduleReminderPresetLayout || !m_scheduleReminderPresetHost) return;
    while (QLayoutItem* item = m_scheduleReminderPresetLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) delete widget;
        delete item;
    }
    m_scheduleReminderPresetButtons.clear();
    const ScheduleAnchorInfo anchor = scheduleAnchorInfo();
    if (!anchor.valid) {
        if (m_scheduleReminderHint)
            m_scheduleReminderHint->setText(QStringLiteral("请先设置日期或时间，再选择相对提醒。"));
        return;
    }
    if (m_scheduleReminderHint)
        m_scheduleReminderHint->setText(QStringLiteral("可添加多项，确定后随日期一起保存"));
    const QVector<int> offsets = reminderPresetOffsets(anchor.allDay);
    for (int index = 0; index < offsets.size(); ++index) {
        const int offset = offsets.at(index);
        auto* button = new QPushButton(offsetLabel(offset), m_scheduleReminderPresetHost);
        button->setObjectName(QStringLiteral("NoteScheduleReminderPreset"));
        button->setProperty("offsetMinutes", offset);
        button->setCheckable(true);
        button->setFixedHeight(28);
        button->setAccessibleName(offsetLabel(offset));
        if (anchor.utc.isValid()) {
            button->setToolTip(QStringLiteral("将在 %1 提醒")
                .arg(localPreview(anchor.utc.addSecs(-static_cast<qint64>(offset) * 60))));
        }
        connect(button, &QPushButton::clicked, this, [this, offset]() {
            toggleScheduleReminderOffset(offset);
        });
        m_scheduleReminderPresetLayout->addWidget(button, index / 2, index % 2);
        m_scheduleReminderPresetButtons.append(button);
    }
    syncScheduleReminderPresetChecks();
}

void DatePickerPopup::syncScheduleReminderPresetChecks()
{
    for (QPushButton* button : m_scheduleReminderPresetButtons) {
        if (!button) continue;
        const int offset = button->property("offsetMinutes").toInt();
        bool selected = false;
        for (const ScheduleReminderRow& row : m_scheduleReminders) {
            if (row.offsetMinutes == offset) { selected = true; break; }
        }
        QSignalBlocker blocker(button);
        button->setChecked(selected);
    }
}

void DatePickerPopup::refreshScheduleReminderUi()
{
    if (!m_scheduleReminderList) return;
    const ScheduleAnchorInfo anchor = scheduleAnchorInfo();
    const int previousRow = m_scheduleReminderList->currentRow();
    QSignalBlocker listBlocker(m_scheduleReminderList);
    m_scheduleReminderList->clear();
    QStringList labels;
    for (const ScheduleReminderRow& row : m_scheduleReminders) {
        QDateTime trigger;
        bool triggerOk = true;
        if (row.hasOriginal) {
            if (!anchor.utc.isValid()) {
                if (!m_baseAnchorValid && row.original.triggerAt.isValid())
                    trigger = row.original.triggerAt.toUTC();
                else
                    triggerOk = false;
            } else if (m_baseAnchorValid && anchor.utc == m_baseAnchorUtc.toUTC()) {
                trigger = row.original.triggerAt.toUTC();
            } else {
                trigger = anchor.utc.addSecs(-static_cast<qint64>(row.offsetMinutes) * 60);
            }
        } else if (anchor.utc.isValid()) {
            trigger = anchor.utc.addSecs(-static_cast<qint64>(row.offsetMinutes) * 60);
        } else {
            triggerOk = false;
        }
        QString text = offsetLabel(row.offsetMinutes);
        if (triggerOk && trigger.isValid())
            text += QLatin1Char(' ') + localPreview(trigger);
        if (row.delivered) text += QStringLiteral(" · 已提醒");
        auto* item = new QListWidgetItem(text, m_scheduleReminderList);
        item->setData(Qt::UserRole, row.offsetMinutes);
        item->setData(Qt::UserRole + 1, row.id);
        item->setData(Qt::UserRole + 2, row.hasOriginal);
        labels.append(offsetLabel(row.offsetMinutes));
    }
    if (previousRow >= 0 && previousRow < m_scheduleReminderList->count())
        m_scheduleReminderList->setCurrentRow(previousRow);
    else
        m_scheduleReminderList->setCurrentRow(-1);
    if (m_scheduleReminderRemove)
        m_scheduleReminderRemove->setEnabled(m_scheduleReminderList->currentRow() >= 0);
    if (m_scheduleReminderSummary) {
        QString summary;
        if (labels.isEmpty()) {
            summary = QStringLiteral("当前：无提醒");
        } else if (labels.size() > 2) {
            summary = QStringLiteral("当前：%1 等 %2 项")
                .arg(labels.mid(0, 2).join(QStringLiteral("、"))).arg(labels.size());
        } else {
            summary = QStringLiteral("当前：%1").arg(labels.join(QStringLiteral("、")));
        }
        m_scheduleReminderSummary->setText(summary);
    }
    if (m_persistentCheck) {
        QSignalBlocker checkBlocker(m_persistentCheck);
        m_persistentCheck->setEnabled(!m_scheduleReminders.isEmpty());
        m_persistentCheck->setChecked(m_persistentReminder);
    }
    updateScheduleReminderPreview();
}

void DatePickerPopup::updateScheduleReminderPreview()
{
    if (!m_scheduleReminderPreview || !m_scheduleReminderAmount || !m_scheduleReminderUnit) return;
    const ScheduleAnchorInfo anchor = scheduleAnchorInfo();
    if (!anchor.utc.isValid()) {
        m_scheduleReminderPreview->clear();
        return;
    }
    const int amount = m_scheduleReminderAmount->value();
    const int unit = qMax(1, m_scheduleReminderUnit->currentData().toInt());
    if (amount < 1 || amount > 999) {
        m_scheduleReminderPreview->clear();
        return;
    }
    const QDateTime trigger = anchor.utc.addSecs(-static_cast<qint64>(amount) * unit * 60);
    m_scheduleReminderPreview->setText(trigger.isValid()
        ? QStringLiteral("将在 %1 提醒").arg(localPreview(trigger)) : QString());
}

bool DatePickerPopup::toggleScheduleReminderOffset(int offsetMinutes)
{
    if (!m_scheduleMode) return false;
    bool present = false;
    for (const ScheduleReminderRow& row : m_scheduleReminders) {
        if (row.offsetMinutes == offsetMinutes) { present = true; break; }
    }
    if (present) {
        for (int index = m_scheduleReminders.size() - 1; index >= 0; --index) {
            if (m_scheduleReminders.at(index).offsetMinutes == offsetMinutes)
                m_scheduleReminders.remove(index);
        }
        if (m_scheduleReminders.isEmpty()) m_persistentReminder = false;
    } else {
        if (!scheduleAnchorInfo().valid) {
            setScheduleMessage(QStringLiteral("请先设置日期或时间，再选择相对提醒。"));
            syncScheduleReminderPresetChecks();
            return false;
        }
        ScheduleReminderRow row;
        row.offsetMinutes = offsetMinutes;
        m_scheduleReminders.append(row);
    }
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
    return true;
}

bool DatePickerPopup::addScheduleCustomReminder()
{
    if (!m_scheduleMode || !m_scheduleReminderAmount || !m_scheduleReminderUnit) return false;
    const ScheduleAnchorInfo anchor = scheduleAnchorInfo();
    if (!anchor.valid) {
        setScheduleMessage(QStringLiteral("请先设置日期或时间，再选择相对提醒。"));
        return false;
    }
    const int amount = m_scheduleReminderAmount->value();
    if (amount < 1 || amount > 999) {
        setScheduleMessage(QStringLiteral("提前量请输入 1–999 的整数。"));
        return false;
    }
    const int unit = qMax(1, m_scheduleReminderUnit->currentData().toInt());
    const int offset = amount * unit;
    bool exists = false;
    for (const ScheduleReminderRow& row : m_scheduleReminders) {
        if (row.offsetMinutes == offset) { exists = true; break; }
    }
    if (!exists) {
        ScheduleReminderRow row;
        row.offsetMinutes = offset;
        m_scheduleReminders.append(row);
    }
    if (m_scheduleReminderCustomForm) m_scheduleReminderCustomForm->hide();
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
    return true;
}

void DatePickerPopup::removeSelectedScheduleReminder()
{
    if (!m_scheduleReminderList) return;
    const int row = m_scheduleReminderList->currentRow();
    if (row < 0 || row >= m_scheduleReminders.size()) return;
    m_scheduleReminders.remove(row);
    if (m_scheduleReminders.isEmpty()) m_persistentReminder = false;
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
}

void DatePickerPopup::cancelScheduleReminder()
{
    if (m_reminderSnapshotValid) {
        m_scheduleReminders = m_reminderSnapshot;
        m_persistentReminder = m_continuousSnapshot;
        m_reminderSnapshotValid = false;
    }
    if (m_scheduleReminderCustomForm) m_scheduleReminderCustomForm->hide();
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
    showMainPage();
}

void DatePickerPopup::commitScheduleReminder()
{
    if (m_scheduleReminderCustomForm && m_scheduleReminderCustomForm->isVisible()) {
        if (!addScheduleCustomReminder()) return;
    }
    if (m_scheduleReminders.isEmpty()) m_persistentReminder = false;
    m_reminderSnapshotValid = false;
    clearScheduleMessage();
    refreshScheduleReminderUi();
    syncScheduleReminderPresetChecks();
    showMainPage();
}

void DatePickerPopup::cancelScheduleRecurrence()
{
    if (m_recurrenceSnapshotValid) {
        m_recurrence = m_recurrenceSnapshot;
        m_recurrenceSnapshotValid = false;
    }
    if (m_customRecurrenceEdit) setInputInvalid(m_customRecurrenceEdit, false);
    clearScheduleMessage();
    showMainPage();
}

QRect DatePickerPopup::scheduleCardRect() const
{
    if (m_card && m_card->width() > 0 && m_card->height() > 0) return m_card->geometry();
    return QRect(kScheduleShadowMargin, kScheduleShadowMargin,
                 qMax(0, width() - 2 * kScheduleShadowMargin),
                 qMax(0, height() - 2 * kScheduleShadowMargin));
}

QRect DatePickerPopup::scheduleAvailableArea() const
{
    QScreen* screen = nullptr;
    if (m_scheduleAnchorValid) screen = kl::screenAt(m_scheduleAnchorRect.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}

int DatePickerPopup::scheduleClampedCardHeight(int desiredHeight) const
{
    int height = qBound(kScheduleMinCardHeight, desiredHeight, kScheduleCardHeight);
    const QRect area = scheduleAvailableArea();
    if (!area.isNull()) {
        const int maxCardHeight = area.height() - 2 * kScheduleShadowMargin
            - 2 * kScheduleScreenEdge;
        if (maxCardHeight > 0) height = qMin(height, maxCardHeight);
    }
    return qMax(1, height);
}

int DatePickerPopup::schedulePreferredCardHeight(int pageIndex) const
{
    if (!m_pages || pageIndex == 0) return kScheduleCardHeight;
    QWidget* page = m_pages->widget(pageIndex);
    if (!page) return kScheduleCardHeight;
    int contentHeight = 0;
    if (page->layout()) contentHeight = page->layout()->sizeHint().height();
    if (contentHeight <= 0) contentHeight = page->sizeHint().height();
    int cardHeight = contentHeight;
    if (m_card && m_card->layout()) {
        const QMargins margins = m_card->layout()->contentsMargins();
        cardHeight += margins.top() + margins.bottom();
    }
    if (m_scheduleMessageLabel && m_scheduleMessageLabel->isVisible()) {
        int messageHeight = m_scheduleMessageLabel->sizeHint().height();
        if (messageHeight <= 0) messageHeight = m_scheduleMessageLabel->height();
        cardHeight += messageHeight;
    }
    return qBound(kScheduleMinCardHeight, cardHeight, kScheduleCardHeight);
}

void DatePickerPopup::positionScheduleWindow(int cardHeight)
{
    resize(kCardWidth + 2 * kScheduleShadowMargin,
           cardHeight + 2 * kScheduleShadowMargin);
    if (!m_scheduleAnchorValid) return;
    const QRect area = scheduleAvailableArea();
    QPoint cardTopLeft(m_scheduleAnchorRect.left(),
                       m_scheduleAnchorRect.bottom() + 1 + kScheduleAnchorGap);
    if (!area.isNull()) {
        const int minLeft = area.left() + kScheduleScreenEdge;
        const int maxLeft = qMax(minLeft,
                                 area.right() + 1 - kScheduleScreenEdge - kCardWidth);
        const int left = qBound(minLeft, m_scheduleAnchorRect.left(), maxLeft);
        const int minTop = area.top() + kScheduleScreenEdge;
        const int maxTop = qMax(minTop,
                                area.bottom() + 1 - kScheduleScreenEdge - cardHeight);
        const int belowTop = m_scheduleAnchorRect.bottom() + 1 + kScheduleAnchorGap;
        const int aboveTop = m_scheduleAnchorRect.top() - kScheduleAnchorGap - cardHeight;
        bool above = m_scheduleAboveAnchor;
        if (above && aboveTop < minTop) above = false;
        if (!above && belowTop + cardHeight > area.bottom() + 1 - kScheduleScreenEdge) {
            if (aboveTop >= minTop) above = true;
        }
        int top = belowTop;
        if (above && aboveTop >= minTop)
            top = aboveTop;
        else if (belowTop + cardHeight <= area.bottom() + 1 - kScheduleScreenEdge)
            top = belowTop;
        else if (aboveTop >= minTop)
            top = aboveTop;
        else
            top = qBound(minTop, belowTop, maxTop);
        m_scheduleAboveAnchor = above;
        cardTopLeft = QPoint(left, top);
    }
    move(cardTopLeft - QPoint(kScheduleShadowMargin, kScheduleShadowMargin));
}

void DatePickerPopup::updateSchedulePopupHeight()
{
    if (!m_scheduleMode || !m_pages || m_pages->count() == 0) return;
    const int desired = schedulePreferredCardHeight(m_pages->currentIndex());
    const int cardHeight = scheduleClampedCardHeight(desired);
    positionScheduleWindow(cardHeight);
    if (layout()) layout()->activate();
    if (m_card) m_card->updateGeometry();
    if (isVisible()) update();
}

void DatePickerPopup::ensureScheduleShadow()
{
    if (!m_scheduleMode) return;
    const QColor shadowColor = ThemeManager::instance().color(ds::ColorToken::Shadow);
    const QRect cardRect = scheduleCardRect();
    if (!m_scheduleShadow.isNull() && m_scheduleShadow.size() == size()
        && m_scheduleShadowColor == shadowColor && m_scheduleShadowCardRect == cardRect) {
        return;
    }
    m_scheduleShadow = blurredScheduleShadowImage(size(), QRectF(cardRect), shadowColor);
    m_scheduleShadowColor = shadowColor;
    m_scheduleShadowCardRect = cardRect;
}

void DatePickerPopup::paintEvent(QPaintEvent* event)
{
    if (!m_scheduleMode) {
        QDialog::paintEvent(event);
        return;
    }
    ensureScheduleShadow();
    if (!m_scheduleShadow.isNull()) {
        QPainter painter(this);
        painter.drawImage(QPoint(0, 0), m_scheduleShadow);
    }
}

void DatePickerPopup::popupBelow(QWidget* anchor)
{
    if (!anchor) return;
    popupAt(QRect(anchor->mapToGlobal(QPoint()), anchor->size()));
}

void DatePickerPopup::popupAt(const QRect& globalAnchor)
{
    if (m_scheduleMode) {
        m_scheduleAnchorRect = globalAnchor;
        m_scheduleAnchorValid = true;
        m_scheduleAboveAnchor = false;
        clearScheduleMessage();
        showMainPage();
    } else {
        m_cleared = false;
        setRangeMode(false);
        showMainPage();
    }
    const int firstDay = configuredFirstDay();
    if (m_firstDay != firstDay) {
        m_firstDay = firstDay;
        refreshWeekdayLabels();
        buildCalendarGrid();
    }

    QScreen* screen = kl::screenAt(globalAnchor.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (m_scheduleMode) {
        positionScheduleWindow(scheduleClampedCardHeight(schedulePreferredCardHeight(0)));
    } else {
        QPoint position(globalAnchor.left() - kShadowMargin,
                        globalAnchor.bottom() + 6 - kShadowMargin);
        if (screen) {
            const QRect area = screen->availableGeometry();
            position.setX(qMax(area.left(), qMin(position.x(), area.right() - width() + 1)));
            position.setY(qMax(area.top(), qMin(position.y(), area.bottom() - height() + 1)));
        }
        move(position);
    }
    // 后台/非前台进程若强行激活失败，Windows 会立刻发出失活并让 Qt::Popup
    // 自动隐藏；已有活动窗口（真实用户交互）时仍照常请求激活。
    const bool hadActiveWindow = QApplication::activeWindow() != nullptr;
    show();
    raise();
    if (!m_scheduleMode || hadActiveWindow) activateWindow();

    bool focused = false;
    if (hasDate() || m_scheduleMode) {
        for (QToolButton* button : m_dayButtons) {
            if (button->isChecked() && button->property("outsideMonth").toBool() == false) {
                button->setFocus();
                focused = true;
                break;
            }
        }
    }
    if (!focused) m_dateButton->setFocus();
}

bool DatePickerPopup::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        auto* button = qobject_cast<QAbstractButton*>(watched);
        if (button && button->isVisible() && button->isEnabled()
            && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            button->click();
            event->accept();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace kl
