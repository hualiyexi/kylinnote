#include "UiCompat.h"
#include "TodayWidget.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>

#include "../app/Branding.h"
#include "../app/TaskStore.h"
#include "../domain/ViewSpec.h"
#include "AppIcons.h"
#include "DatePickerPopup.h"
#include "PopupMenu.h"
#include "ResizeGrip.h"
#include "design/ThemeManager.h"
#include "design/TypeSystem.h"

namespace kl {
namespace {

constexpr int kShadowMargin = 10;
constexpr int kCornerRadius = 12;
constexpr int kShadowTemplate = 128;
constexpr int kScopeMenuWidth = 238;

enum ItemRole {
    EntityIdRole = Qt::UserRole,
    ItemKindRole = Qt::UserRole + 1,
    SectionKeyRole = Qt::UserRole + 2
};

bool timeScope(ViewScope scope) {
    return scope == ViewScope::Today || scope == ViewScope::Tomorrow
        || scope == ViewScope::Next7Days;
}

bool timeScopeDateMatches(ViewScope scope, const QDate& date, const QDate& today) {
    if (!date.isValid()) return false;
    if (scope == ViewScope::Today) return date <= today;
    if (scope == ViewScope::Tomorrow) return date == today.addDays(1);
    if (scope == ViewScope::Next7Days) return date <= today.addDays(6);
    return false;
}

ViewSpec viewSpecFor(const QString& scopeKey, TaskStore* store, bool showCompleted,
                     bool* timeScopeOut = nullptr) {
    ViewSpec spec;
    bool isTime = false;
    if (scopeKey == QLatin1String("today")) {
        spec.scope = ViewScope::Today;
        spec.renderer = ViewRenderer::Time;
        isTime = true;
    } else if (scopeKey == QLatin1String("tomorrow")) {
        spec.scope = ViewScope::Tomorrow;
        spec.renderer = ViewRenderer::Time;
        isTime = true;
    } else if (scopeKey == QLatin1String("next7")) {
        spec.scope = ViewScope::Next7Days;
        spec.renderer = ViewRenderer::Time;
        isTime = true;
    } else if (scopeKey == QLatin1String("all")) {
        spec.scope = ViewScope::AllLists;
        spec.renderer = ViewRenderer::List;
    } else if (scopeKey == QLatin1String("inbox")) {
        spec.scope = ViewScope::List;
        spec.listId = store ? store->inboxListId() : QString();
        spec.renderer = ViewRenderer::List;
    } else if (scopeKey.startsWith(QLatin1String("list:"))) {
        spec.scope = ViewScope::List;
        spec.listId = scopeKey.mid(5);
        spec.renderer = ViewRenderer::List;
    } else {
        spec.scope = ViewScope::List;
        spec.listId = store ? store->inboxListId() : QString();
        spec.renderer = ViewRenderer::List;
    }
    spec.showCompleted = showCompleted;
    if (timeScopeOut) *timeScopeOut = isTime;
    return spec;
}

bool completedVisibleInScope(const Entity& task, const QString& scopeKey, TaskStore* store,
                             const QDate& today, const QSet<QString>& archived) {
    if (!store || task.kind != EntityKind::Task || task.status != TaskStatus::Completed
        || task.deleted) return false;
    bool isTime = false;
    const ViewSpec spec = viewSpecFor(scopeKey, store, true, &isTime);
    if (isTime) {
        if (archived.contains(task.listId)) return false;
        return timeScopeDateMatches(spec.scope, effectiveDate(task), today);
    }
    return contains(task, spec, today, archived);
}

bool activeVisibleInScope(const Entity& entity, const QString& scopeKey, TaskStore* store,
                          const QDate& today, const QSet<QString>& archived) {
    if (!store) return false;
    ViewSpec spec = viewSpecFor(scopeKey, store, false);
    return contains(entity, spec, today, archived);
}

QIcon listIconFor(const TaskList& list, int size) {
    QString name = list.icon;
    if (name.isEmpty()) {
        if (list.inbox) name = QStringLiteral("inbox-list");
        else if (list.kind == EntityKind::Note) name = QStringLiteral("note-list");
        else name = QStringLiteral("normal-list");
    }
    const QColor color = ThemeManager::instance().color(ds::ColorToken::TextSecondary);
    if (AppIcons::hasIcon(name)) return AppIcons::icon(name, color, size);
    QPixmap pixmap(size * 2, size * 2);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont font = ds::emojiFont();
    int pixelSize = qBound(8, size, 19);
    font.setPixelSize(pixelSize);
    QFontMetricsF metrics(font);
    QRectF bounds = metrics.boundingRect(name);
    while (pixelSize > 8 && (bounds.width() > size || bounds.height() > size)) {
        font.setPixelSize(--pixelSize);
        metrics = QFontMetricsF(font);
        bounds = metrics.boundingRect(name);
    }
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, name);
    painter.end();
    return QIcon(pixmap);
}

QImage blurredShadowTemplate(const QColor& color) {
    const int size = kShadowTemplate;
    QImage source(size, size, QImage::Format_ARGB32_Premultiplied);
    source.fill(Qt::transparent);
    {
        QPainter painter(&source);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        const QRectF card(kShadowMargin, kShadowMargin,
                          size - 2 * kShadowMargin, size - 2 * kShadowMargin);
        painter.drawRoundedRect(card.translated(0, 2), kCornerRadius, kCornerRadius);
    }
    constexpr int radius = 10;
    constexpr double sigma = 4.0;
    const int width = size, height = size;
    QVector<double> input(width * height);
    for (int y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        for (int x = 0; x < width; ++x) input[y * width + x] = qAlpha(row[x]) / 255.0;
    }
    QVector<double> kernel(radius * 2 + 1);
    double sum = 0.0;
    for (int i = -radius; i <= radius; ++i) {
        const double value = std::exp(-(i * i) / (2.0 * sigma * sigma));
        kernel[i + radius] = value;
        sum += value;
    }
    for (double& value : kernel) value /= sum;
    QVector<double> temporary(width * height, 0.0), output(width * height, 0.0);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int k = -radius; k <= radius; ++k)
                temporary[y * width + x] +=
                    input[y * width + qBound(0, x + k, width - 1)] * kernel[k + radius];
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int k = -radius; k <= radius; ++k)
                output[y * width + x] +=
                    temporary[qBound(0, y + k, height - 1) * width + x] * kernel[k + radius];
    QImage shadow(size, size, QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<QRgb*>(shadow.scanLine(y));
        for (int x = 0; x < width; ++x) {
            QColor pixel(color);
            pixel.setAlphaF(qMin(1.0, output[y * width + x] * 0.26));
            row[x] = pixel.rgba();
        }
    }
    return shadow.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QRect availableGeometryAt(const QPoint& globalPoint) {
    QScreen* screen = kl::screenAt(globalPoint);
    if (!screen) screen = QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}

void repolish(QWidget* widget) {
    if (!widget || !widget->style()) return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QString dateChipText(const QDate& date, const QDate& today) {
    if (!date.isValid()) return QString();
    if (date == today) return QStringLiteral("今天");
    if (date == today.addDays(1)) return QStringLiteral("明天");
    return date.toString(QStringLiteral("M月d日"));
}

QString taskDateLabel(const Entity& task, const QDate& today) {
    const QDate date = effectiveDate(task);
    if (!date.isValid()) return QString();
    const bool completed = task.kind == EntityKind::Task && task.status == TaskStatus::Completed;
    if (completed) return dateChipText(date, today);
    // 日期列保持短文本：过期用红色体现，完整时刻与过期天数放入 tooltip。
    if (date < today) return date.toString(QStringLiteral("M月d日"));
    if (task.dueAt.isValid() && toAppTime(task.dueAt).date() == today)
        return toAppTime(task.dueAt).time().toString(QStringLiteral("HH:mm"));
    if (!task.allDayDate.isValid() && !task.dueAt.isValid() && task.startAt.isValid()
        && toAppTime(task.startAt).date() == today)
        return toAppTime(task.startAt).time().toString(QStringLiteral("HH:mm"));
    return dateChipText(date, today);
}

void sortPinned(QVector<Entity>* items) {
    std::sort(items->begin(), items->end(), [](const Entity& a, const Entity& b) {
        if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
        if (a.pinnedAt != b.pinnedAt) return a.pinnedAt > b.pinnedAt;
        return a.id < b.id;
    });
}

void sortByDate(QVector<Entity>* items) {
    std::sort(items->begin(), items->end(), [](const Entity& a, const Entity& b) {
        const QDate ad = effectiveDate(a), bd = effectiveDate(b);
        if (ad != bd) return ad < bd;
        if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
        return a.id < b.id;
    });
}

void sortByCreated(QVector<Entity>* items) {
    std::sort(items->begin(), items->end(), [](const Entity& a, const Entity& b) {
        if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
        if (a.createdAt != b.createdAt) return a.createdAt > b.createdAt;
        return a.id < b.id;
    });
}

void sortCompleted(QVector<Entity>* items) {
    std::sort(items->begin(), items->end(), [](const Entity& a, const Entity& b) {
        const QDateTime ad = a.completedAt.isValid() ? a.completedAt : a.updatedAt;
        const QDateTime bd = b.completedAt.isValid() ? b.completedAt : b.updatedAt;
        if (ad != bd) {
            if (ad.isValid() != bd.isValid()) return ad.isValid();
            return ad > bd;
        }
        return a.id < b.id;
    });
}

QIcon chevronIcon(bool expanded) {
    return AppIcons::icon(expanded ? QStringLiteral("chevron-bold-down")
                                   : QStringLiteral("chevron-right"),
                          ds::ColorToken::TextSecondary, 14);
}

// 任务行自绘：复选框与笔记图标显式使用语义令牌，避免 Fusion 指示器在
// 深色/透明窗口下画成实心黑块；分组行交给基础 delegate 绘制图标与计数。
class WidgetDropdown final : public QToolButton {
public:
    WidgetDropdown(bool heading, QWidget* parent) : QToolButton(parent), m_heading(heading) {
        setSizePolicy(heading ? QSizePolicy::Preferred : QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override {
        const int label = text().isEmpty() ? 0 : kGap + kl::textWidth(fontMetrics(), text());
        return QSize(qMin(m_heading ? 260 : 142, 2 * inset() + iconSize().width()
                          + label + kGap + kArrow), m_heading ? 30 : 28);
    }

    QSize minimumSizeHint() const override {
        return m_heading ? QSize(2 * inset() + iconSize().width() + kGap + kArrow, 30) : sizeHint();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        using C = ds::ColorToken;
        const auto& theme = ThemeManager::instance();
        const bool accent = property("accent").toBool();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool enabled = isEnabled();
        painter.setPen(enabled && m_heading && hasFocus() ? QPen(theme.color(C::FocusRing)) : QPen(Qt::NoPen));
        painter.setBrush(enabled && (underMouse() || isDown()) ? QBrush(theme.color(C::Hover)) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(bounds, 7, 7);

        const QRect glyph(inset(), (height() - iconSize().height()) / 2,
                          iconSize().width(), iconSize().height());
        icon().paint(&painter, glyph, Qt::AlignCenter, enabled ? QIcon::Normal : QIcon::Disabled);
        const int arrowX = width() - inset() - kArrow;
        const QRectF arrow(arrowX, (height() - kArrow) / 2.0, kArrow, kArrow);
        AppIcons::paint(&painter, IconId::ChevronDown, arrow,
                        theme.color(enabled ? C::TextSecondary : C::MenuDisabled));
        const int textX = glyph.right() + 1 + kGap;
        const QRect label(textX, 0, qMax(0, arrowX - kGap - textX), height());
        painter.setFont(font());
        const C ink = m_heading ? C::Text : accent ? C::Primary : C::TextSecondary;
        painter.setPen(theme.color(enabled ? ink : C::MenuDisabled));
        painter.drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
                         fontMetrics().elidedText(text(), Qt::ElideRight, label.width()));
    }

private:
    static constexpr int kGap = 5;
    static constexpr int kArrow = 12;
    int inset() const { return m_heading ? 2 : 6; }
    bool m_heading;
};

constexpr int kRowIcon = 15;
constexpr int kRowInset = 3;
constexpr int kTitleGap = 8;
constexpr int kDateInset = 5;

QRect rowIconRect(const QRect& row) {
    return QRect(row.left() + kRowInset, row.top() + (row.height() - kRowIcon) / 2,
                 kRowIcon, kRowIcon);
}

class TodayItemDelegate final : public QStyledItemDelegate {
public:
    explicit TodayItemDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        if (index.column() == 1) {
            QStyleOptionViewItem opt(option);
            initStyleOption(&opt, index);
            size.setWidth(qMax(size.width(), kl::textWidth(QFontMetrics(opt.font), opt.text)
                                                  + 2 * kDateInset));
        }
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const QModelIndex title = index.sibling(index.row(), 0);
        if (title.data(ItemKindRole).toString() != QLatin1String("item")) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        using C = ds::ColorToken;
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const QRect row = option.rect;
        const auto& theme = ThemeManager::instance();
        const bool firstColumn = index.column() == 0;
        const QRect glyph = rowIconRect(row);
        const int textLeft = glyph.right() + 1 + kTitleGap;
        painter->save();
        painter->setClipRect(row, Qt::IntersectClip);
        if (opt.state & QStyle::State_Selected) {
            painter->fillRect(row, theme.color(C::RowSelected));
        } else if (opt.state & QStyle::State_MouseOver) {
            painter->fillRect(row, theme.color(C::RowHover));
        }
        if (index.row() + 1 < index.model()->rowCount(index.parent())) {
            const int left = firstColumn ? textLeft : row.left();
            const int right = row.right() + 1 - (firstColumn ? 0 : kDateInset);
            if (right > left)
                painter->fillRect(left, row.bottom(), right - left, 1, theme.color(C::Divider));
        }

        if (firstColumn) {
            painter->setRenderHint(QPainter::Antialiasing);
            if (title.flags().testFlag(Qt::ItemIsUserCheckable)) {
                const QRectF box = QRectF(glyph).adjusted(0.5, 0.5, -0.5, -0.5);
                const bool checked = title.data(Qt::CheckStateRole).toInt() == Qt::Checked;
                painter->setPen(checked ? QPen(Qt::NoPen) : QPen(theme.color(C::TextTertiary)));
                painter->setBrush(checked ? QBrush(theme.color(C::Primary)) : QBrush(Qt::NoBrush));
                painter->drawRoundedRect(box, 4, 4);
                if (checked)
                    AppIcons::paint(painter, IconId::Check, box.adjusted(2, 2, -2, -2),
                                    theme.color(C::OnPrimary));
            } else {
                AppIcons::paint(painter, IconId::Note, glyph, theme.color(C::TextSecondary));
            }
        }
        const QVariant foreground = index.data(Qt::ForegroundRole);
        painter->setPen(foreground.isValid() ? foreground.value<QBrush>().color() : theme.color(C::Text));
        painter->setFont(opt.font);
        const QRect textRect = firstColumn ? row.adjusted(textLeft - row.left(), 0, -3, 0)
                                           : row.adjusted(kDateInset, 0, -kDateInset, 0);
        if (textRect.width() > 0)
            painter->drawText(textRect, Qt::AlignVCenter | (firstColumn ? Qt::AlignLeft : Qt::AlignRight),
                              QFontMetrics(opt.font).elidedText(opt.text, Qt::ElideRight, textRect.width()));
        painter->restore();
    }
};

}  // namespace

TodayWidget::TodayWidget(TaskStore* store, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint
                         | Qt::WindowStaysOnBottomHint),
      m_store(store) {
    setAttribute(Qt::WA_QuitOnClose, false);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    setObjectName(QStringLiteral("TodayWidget"));
    setWindowTitle(QStringLiteral("今日任务 · %1").arg(Branding::displayName()));
    setMinimumSize(300, 280);
    resize(380, 520);
    setFont(ds::qfont(ds::FontScene::Body));
    m_today = toAppTime(appNow()).date();

    m_ready = false;
    buildUi();
    buildMenus();

    m_refreshTimer.setSingleShot(true);
    connect(&m_refreshTimer, &QTimer::timeout, this, &TodayWidget::refresh);
    if (store) {
        connect(store, &TaskStore::taskChanged, this, &TodayWidget::scheduleRefresh);
        connect(store, &TaskStore::tasksReset, this, &TodayWidget::scheduleRefresh);
        connect(store, &TaskStore::groupsChanged, this, &TodayWidget::scheduleRefresh);
        connect(store, &QObject::destroyed, this, [this]() {
            m_store.clear();
            hide();
        });
    }
    m_dayTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_dayTimer, &QTimer::timeout, this, [this]() {
        const QDate current = toAppTime(appNow()).date();
        if (current != m_today) scheduleRefresh();
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ds::Theme) {
                m_shadow = QImage();
                m_shadowColor = QColor();
                applyTheme();
            });

    applyTheme();
    refresh();
    m_lastGeometry = geometry();
    m_ready = true;
}

TodayWidget::~TodayWidget() {
    // 销毁原生窗口会转移焦点；不要再更新正在销毁的子控件。
    disconnect(m_quickFocusConnection);
}

void TodayWidget::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);
    root->setSpacing(0);

    m_card = new QWidget(this);
    m_card->setObjectName(QStringLiteral("TodayCard"));
    m_card->setAttribute(Qt::WA_StyledBackground, true);
    m_card->installEventFilter(this);
    root->addWidget(m_card);

    auto* layout = new QVBoxLayout(m_card);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(8);

    m_header = new QWidget(m_card);
    m_header->setObjectName(QStringLiteral("TodayHeader"));
    m_header->setAttribute(Qt::WA_StyledBackground, false);
    m_header->installEventFilter(this);
    auto* headerLayout = new QHBoxLayout(m_header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(4);

    m_scopeButton = new WidgetDropdown(true, m_header);
    m_scopeButton->setObjectName(QStringLiteral("TodayScopeButton"));
    m_scopeButton->setCursor(Qt::PointingHandCursor);
    m_scopeButton->setFocusPolicy(Qt::StrongFocus);
    QFont titleFont = ds::qfont(ds::FontScene::Section);
    titleFont.setPointSizeF(12.0);
    m_scopeButton->setFont(titleFont);
    m_scopeButton->setIconSize(QSize(16, 16));
    connect(m_scopeButton, &QToolButton::clicked, this, &TodayWidget::showScopeMenu);
    headerLayout->addWidget(m_scopeButton, 0, Qt::AlignVCenter);
    headerLayout->addStretch(1);

    m_moreButton = new QToolButton(m_header);
    m_moreButton->setObjectName(QStringLiteral("TodayMoreButton"));
    m_moreButton->setAutoRaise(true);
    m_moreButton->setCursor(Qt::PointingHandCursor);
    m_moreButton->setFocusPolicy(Qt::StrongFocus);
    m_moreButton->setIconSize(QSize(18, 18));
    m_moreButton->setFixedSize(30, 30);
    m_moreButton->setToolTip(QStringLiteral("更多"));
    m_moreButton->setAccessibleName(QStringLiteral("更多选项"));
    connect(m_moreButton, &QToolButton::clicked, this, &TodayWidget::showMoreMenu);
    headerLayout->addWidget(m_moreButton, 0, Qt::AlignVCenter);
    layout->addWidget(m_header);

    m_quickRow = new QFrame(m_card);
    m_quickRow->setObjectName(QStringLiteral("TodayQuickRow"));
    m_quickRow->setAttribute(Qt::WA_StyledBackground, true);
    m_quickRow->setFixedHeight(38);
    auto* quickLayout = new QHBoxLayout(m_quickRow);
    quickLayout->setContentsMargins(8, 3, 4, 3);
    quickLayout->setSpacing(4);

    m_quickIcon = new QLabel(m_quickRow);
    m_quickIcon->setObjectName(QStringLiteral("TodayQuickIcon"));
    m_quickIcon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_quickIcon->setFixedSize(18, 18);
    m_quickIcon->setAlignment(Qt::AlignCenter);
    quickLayout->addWidget(m_quickIcon, 0, Qt::AlignVCenter);

    m_quickAdd = new QLineEdit(m_quickRow);
    m_quickAdd->setObjectName(QStringLiteral("TodayQuickAdd"));
    m_quickAdd->setPlaceholderText(QStringLiteral("添加任务"));
    m_quickAdd->setAccessibleName(QStringLiteral("添加任务"));
    m_quickAdd->setMaxLength(500);
    m_quickAdd->setFrame(false);
    m_quickAdd->setMinimumWidth(32);
    quickLayout->addWidget(m_quickAdd, 1);

    m_dateButton = new WidgetDropdown(false, m_quickRow);
    m_dateButton->setObjectName(QStringLiteral("TodayDateButton"));
    m_dateButton->setCursor(Qt::PointingHandCursor);
    m_dateButton->setFocusPolicy(Qt::StrongFocus);
    m_dateButton->setFont(ds::qfont(ds::FontScene::Menu));
    m_dateButton->setIconSize(QSize(16, 16));
    connect(m_dateButton, &QToolButton::clicked, this, &TodayWidget::openQuickDatePicker);
    quickLayout->addWidget(m_dateButton, 0, Qt::AlignVCenter);

    m_addButton = new QPushButton(m_quickRow);
    m_addButton->setObjectName(QStringLiteral("TodayAdd"));
    m_addButton->setCursor(Qt::PointingHandCursor);
    m_addButton->setFixedSize(28, 28);
    m_addButton->setIconSize(QSize(18, 18));
    m_addButton->setEnabled(false);
    m_addButton->hide();
    m_addButton->setToolTip(QStringLiteral("添加任务（回车）"));
    m_addButton->setAccessibleName(QStringLiteral("添加任务"));
    connect(m_addButton, &QPushButton::clicked, this, &TodayWidget::addTask);
    quickLayout->addWidget(m_addButton, 0, Qt::AlignVCenter);

    connect(m_quickAdd, &QLineEdit::textChanged, this, [this](const QString& title) {
        const bool canAdd = !title.trimmed().isEmpty() && m_store;
        m_addButton->setEnabled(canAdd);
        m_addButton->setVisible(canAdd);
        if (title.trimmed().isEmpty() && m_messageIsHint) clearMessage();
    });
    m_quickFocusConnection = connect(qApp, &QApplication::focusChanged, this,
                                     [this]() { updateQuickFocus(); });
    connect(m_quickAdd, &QLineEdit::returnPressed, this, &TodayWidget::addTask);
    layout->addWidget(m_quickRow);

    m_message = new QLabel(m_card);
    m_message->setObjectName(QStringLiteral("TodayError"));
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);

    m_tasks = new QTreeWidget(m_card);
    m_tasks->setObjectName(QStringLiteral("TodayTasks"));
    m_tasks->setAccessibleName(QStringLiteral("任务清单"));
    m_tasks->setHeaderHidden(true);
    m_tasks->setColumnCount(2);
    m_tasks->setRootIsDecorated(false);
    m_tasks->setIndentation(10);
    m_tasks->setUniformRowHeights(false);
    m_tasks->setExpandsOnDoubleClick(false);
    m_tasks->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tasks->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tasks->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tasks->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_tasks->setFrameShape(QFrame::NoFrame);
    m_tasks->setMouseTracking(true);
    m_tasks->viewport()->setAttribute(Qt::WA_Hover, true);
    m_tasks->viewport()->installEventFilter(this);
    m_tasks->setItemDelegate(new TodayItemDelegate(m_tasks));
    m_tasks->header()->setStretchLastSection(false);
    m_tasks->header()->setMinimumSectionSize(68);
    m_tasks->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tasks->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tasks->setIconSize(QSize(14, 14));
    layout->addWidget(m_tasks, 1);

    connect(m_tasks, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (!item || column != 0) return;
        if (item->data(0, ItemKindRole).toString() != QLatin1String("item")) return;
        const QString id = item->data(0, EntityIdRole).toString();
        if (id.isEmpty()) return;
        const Qt::CheckState state = item->checkState(0);
        if (state == Qt::Checked) setTaskChecked(id, true);
        else if (state == Qt::Unchecked) setTaskChecked(id, false);
    });
    connect(m_tasks, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item) return;
        if (item->data(0, ItemKindRole).toString() != QLatin1String("section")) return;
        const QString key = item->data(0, SectionKeyRole).toString();
        if (key.isEmpty()) return;
        const bool collapsed = item->isExpanded();
        if (collapsed) m_collapsedSections.insert(key);
        else m_collapsedSections.remove(key);
        item->setExpanded(!collapsed);
        item->setIcon(0, chevronIcon(!collapsed));
    });
    connect(m_tasks, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item) return;
        if (item->data(0, ItemKindRole).toString() != QLatin1String("item")) return;
        const QString id = item->data(0, EntityIdRole).toString();
        if (!id.isEmpty()) emit taskOpenRequested(id);
    });

    m_empty = new QLabel(QStringLiteral("暂无任务"), m_card);
    m_empty->setObjectName(QStringLiteral("TodayEmpty"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    layout->addWidget(m_empty, 1);

    m_grip = new ResizeGrip(this);
    m_grip->raise();
    repositionGrip();
}

void TodayWidget::buildMenus() {
    m_scopeMenu = new PopupMenu(this);
    m_scopeMenu->setObjectName(QStringLiteral("TodayScopeMenu"));
    m_scopeMenu->setFont(ds::qfont(ds::FontScene::Menu));
    m_scopeMenu->setAccessibleName(QStringLiteral("切换清单"));
    m_scopeMenu->setWindowTitle(QStringLiteral("切换清单"));
    m_scopeMenu->installEventFilter(this);

    m_moreMenu = new PopupMenu(this);
    m_moreMenu->setObjectName(QStringLiteral("TodayMoreMenu"));
    m_moreMenu->setFont(ds::qfont(ds::FontScene::Menu));
    m_moreMenu->setAccessibleName(QStringLiteral("更多选项"));
    m_moreMenu->setWindowTitle(QStringLiteral("更多选项"));
    m_moreMenu->setMinimumWidth(164 + 2 * PopupMenu::shadowMargin());

    m_showCompletedAction = m_moreMenu->addAction(QStringLiteral("显示已完成"));
    m_showCompletedAction->setObjectName(QStringLiteral("TodayShowCompletedAction"));
    m_showCompletedAction->setCheckable(true);
    connect(m_showCompletedAction, &QAction::triggered, this, [this](bool checked) {
        if (m_showCompleted == checked) return;
        m_showCompleted = checked;
        clearMessage();
        refresh();
        if (m_ready && !m_restoring) emit presentationChanged();
    });
    m_moreMenu->addSeparator();
    QAction* closeAction = m_moreMenu->addAction(QStringLiteral("关闭"));
    closeAction->setObjectName(QStringLiteral("TodayCloseAction"));
    connect(closeAction, &QAction::triggered, this, [this]() { close(); });
    connect(m_moreMenu, &QMenu::aboutToShow, this, [this]() {
        if (m_showCompletedAction) {
            m_showCompletedAction->setChecked(m_showCompleted);
            m_showCompletedAction->setIcon(AppIcons::icon(
                m_showCompleted ? IconId::Check : IconId::Done,
                ds::ColorToken::TextSecondary, 16));
        }
        if (auto* close = m_moreMenu->findChild<QAction*>(QStringLiteral("TodayCloseAction")))
            close->setIcon(AppIcons::icon(IconId::Close, ds::ColorToken::TextSecondary, 16));
    });
    connect(m_scopeMenu, &QMenu::aboutToHide, this, [this]() { scheduleBottomCheck(); });
    connect(m_moreMenu, &QMenu::aboutToHide, this, [this]() {
        if (m_moreButton && m_moreButton->isEnabled()
            && (isActiveWindow() || QApplication::activeWindow() == this))
            m_moreButton->setFocus(Qt::PopupFocusReason);
        scheduleBottomCheck();
    });
}

void TodayWidget::applyTheme() {
    using C = ds::ColorToken;
    const auto color = [](C token) { return ThemeManager::instance().color(token).name(); };
    const QString text = color(C::Text);
    const QString textSecondary = color(C::TextSecondary);
    const QString surface = color(C::Surface);
    const QString border = color(C::Border);
    const QString hover = color(C::Hover);
    const QString focusRing = color(C::FocusRing);
    const QString quickAddBg = color(C::QuickAddBg);
    const QString selection = color(C::Selection);
    const QString primary = color(C::Primary);
    const QString primarySoft = color(C::PrimarySoft);
    const QString disabled = color(C::MenuDisabled);
    const QString danger = color(C::Danger);
    const QString warning = color(C::Warning);
    const QString rowHover = color(C::RowHover);

    setStyleSheet(QStringLiteral(
        "QWidget#TodayCard{background:%1;border:1px solid %2;border-radius:12px;}"
        "QWidget#TodayHeader{background:transparent;}"
        "QToolButton#TodayMoreButton{background:transparent;border:1px solid transparent;"
        "border-radius:7px;padding:4px;color:%6;}"
        "QToolButton#TodayMoreButton:hover{background:%4;}"
        "QToolButton#TodayMoreButton:focus{border-color:%5;}"
        "QWidget#TodayQuickRow{background:%7;border:1px solid transparent;border-radius:8px;}"
        "QWidget#TodayQuickRow[focused=\"true\"]{background:%1;border-color:%9;}"
        "QLabel#TodayQuickIcon{background:transparent;}"
        "QLineEdit#TodayQuickAdd{background:transparent;border:0;border-radius:0;padding:0 2px;"
        "color:%3;selection-background-color:%8;selection-color:%3;}"
        "QPushButton#TodayAdd{background:transparent;border:1px solid transparent;border-radius:7px;padding:0;}"
        "QPushButton#TodayAdd:hover{background:%10;}"
        "QPushButton#TodayAdd:pressed{background:%8;}"
        "QPushButton#TodayAdd:focus{border-color:%5;}"
        "QLabel#TodayError{color:%12;padding:0 2px;}"
        "QLabel#TodayError[hint=\"true\"]{color:%13;}"
        "QLabel#TodayEmpty{color:%6;}"
        "QTreeWidget#TodayTasks{background:transparent;border:0;outline:0;}"
        "QTreeWidget#TodayTasks::item{border:0;padding:0;}"
        "QTreeWidget#TodayTasks::item:hover{background:%14;}"
        "QTreeWidget#TodayTasks::item:selected{background:%8;color:%3;}"
        "QTreeWidget#TodayTasks::item:disabled{color:%11;}"
        "QScrollArea#TodayScopeScroll{background:transparent;border:0;}"
        "QScrollArea#TodayScopeScroll > QWidget{background:transparent;}")
        .arg(surface).arg(border).arg(text).arg(hover).arg(focusRing)
        .arg(textSecondary).arg(quickAddBg).arg(selection).arg(primary)
        .arg(primarySoft).arg(disabled).arg(danger).arg(warning).arg(rowHover));

    updateShadow();
    m_quickIcon->setPixmap(AppIcons::icon(IconId::Add, C::TextTertiary, 16).pixmap(16, 16));
    m_addButton->setIcon(AppIcons::icon(QStringLiteral("send"), C::Primary, 18));
    repolish(m_quickRow);
    updateHeader();
    updateQuickDateUi();
    if (m_grip)
        m_grip->setInkColor(ThemeManager::instance().color(C::TextTertiary));
    update();
    scheduleRefresh();
}

void TodayWidget::updateShadow() {
    const QColor color = ThemeManager::instance().color(ds::ColorToken::Shadow);
    if (!m_shadow.isNull() && m_shadowColor == color) return;
    m_shadow = blurredShadowTemplate(color);
    m_shadowColor = color;
}

QString TodayWidget::scopeLabel(const QString& key) const {
    if (key == QLatin1String("today")) return QStringLiteral("今天");
    if (key == QLatin1String("tomorrow")) return QStringLiteral("明天");
    if (key == QLatin1String("next7")) return QStringLiteral("最近7天");
    if (key == QLatin1String("all")) return QStringLiteral("所有");
    QString listId = key == QLatin1String("inbox")
        ? (m_store ? m_store->inboxListId() : QString()) : key.mid(5);
    if (m_store) {
        for (const TaskList& list : m_store->lists()) {
            if (list.id == listId && !list.name.isEmpty()) return list.name;
        }
    }
    return QStringLiteral("收集箱");
}

QIcon TodayWidget::scopeIcon(const QString& key, int size) const {
    using C = ds::ColorToken;
    if (key == QLatin1String("today")) return AppIcons::icon(IconId::Today, C::Text, size);
    if (key == QLatin1String("tomorrow")) return AppIcons::icon(IconId::Tomorrow, C::Text, size);
    if (key == QLatin1String("next7")) return AppIcons::icon(IconId::Upcoming, C::Text, size);
    if (key == QLatin1String("all")) return AppIcons::icon(IconId::All, C::Text, size);
    QString listId = key == QLatin1String("inbox")
        ? (m_store ? m_store->inboxListId() : QString()) : key.mid(5);
    if (m_store) {
        for (const TaskList& list : m_store->lists()) {
            if (list.id == listId) return listIconFor(list, size);
        }
    }
    return AppIcons::icon(IconId::Inbox, C::Text, size);
}

void TodayWidget::updateHeader() {
    if (!m_scopeButton) return;
    const QString label = scopeLabel(m_scopeKey);
    m_scopeButton->setText(label);
    m_scopeButton->setIcon(scopeIcon(m_scopeKey, 16));
    m_scopeButton->setAccessibleName(QStringLiteral("%1，点击切换清单").arg(label));
    m_scopeButton->setToolTip(QStringLiteral("切换清单：%1").arg(label));
    m_moreButton->setIcon(AppIcons::icon(IconId::More, ds::ColorToken::TextSecondary, 18));
    setWindowTitle(QStringLiteral("%1 · %2").arg(label, Branding::displayName()));
}

QString TodayWidget::defaultListId() const {
    if (!m_store) return QString();
    if (m_scopeKey == QLatin1String("inbox")) return m_store->inboxListId();
    if (m_scopeKey.startsWith(QLatin1String("list:"))) return m_scopeKey.mid(5);
    return m_store->inboxListId();
}

QDate TodayWidget::defaultScopeDate() const {
    // 仅“今天/明天”视图自动带默认日期；其他智能范围需用户明确选日期。
    if (m_scopeKey == QLatin1String("today")) return m_today;
    if (m_scopeKey == QLatin1String("tomorrow")) return m_today.addDays(1);
    return QDate();
}

bool TodayWidget::hasDraft() const {
    return m_quickAdd && !m_quickAdd->text().trimmed().isEmpty();
}

void TodayWidget::showMessage(const QString& text, bool hint) {
    if (!m_message) return;
    m_messageIsHint = hint;
    m_message->setProperty("hint", hint);
    repolish(m_message);
    m_message->setText(text);
    m_message->setVisible(!text.isEmpty());
}

void TodayWidget::clearMessage() {
    if (!m_message) return;
    m_messageIsHint = false;
    m_message->setProperty("hint", false);
    m_message->setText(QString());
    m_message->hide();
}

void TodayWidget::updateQuickDateUi() {
    if (!m_dateButton) return;
    QString text;
    QDate date;
    bool hasTime = false;
    QDateTime dueAt;
    if (m_dateDraft.touched) {
        if (m_dateDraft.cleared) {
            text = QStringLiteral("无日期");
        } else {
            hasTime = m_dateDraft.hasTime;
            dueAt = m_dateDraft.dueAt;
            date = hasTime ? toAppTime(dueAt).date() : m_dateDraft.allDayDate;
            if (!date.isValid()) {
                text = QStringLiteral("无日期");
            } else if (hasTime) {
                const QDateTime local = toAppTime(dueAt);
                text = dateChipText(local.date(), m_today) + QStringLiteral(" ")
                    + local.time().toString(QStringLiteral("HH:mm"));
            } else {
                text = dateChipText(date, m_today);
            }
        }
    } else {
        date = defaultScopeDate();
        text = dateChipText(date, m_today);
    }
    m_dateButton->setText(text);
    QString tip = text.isEmpty() ? QStringLiteral("设置任务日期（默认无日期）")
                                 : QStringLiteral("日期：%1").arg(text);
    if (m_dateDraft.touched && !m_dateDraft.cleared) {
        if (m_dateDraft.reminder.isValid())
            tip += QStringLiteral("；提醒：%1").arg(
                toAppTime(m_dateDraft.reminder).toString(QStringLiteral("M月d日 HH:mm")));
        if (!m_dateDraft.recurrence.isEmpty()
            && m_dateDraft.recurrence != QLatin1String("none"))
            tip += QStringLiteral("；重复：%1").arg(recurrenceLabel(m_dateDraft.recurrence));
        if (m_dateDraft.continuous) tip += QStringLiteral("；持续提醒");
    }
    m_dateButton->setToolTip(tip);
    m_dateButton->setAccessibleName(tip);
    updateQuickFocus();
}

void TodayWidget::updateQuickFocus() {
    QWidget* focused = QApplication::focusWidget();
    const bool active = (focused && m_quickRow->isAncestorOf(focused)) || m_datePicker;
    if (m_quickRow->property("focused").toBool() != active) {
        m_quickRow->setProperty("focused", active);
        repolish(m_quickRow);
    }
    using C = ds::ColorToken;
    const bool accent = active || (m_dateDraft.touched && !m_dateDraft.cleared);
    m_dateButton->setProperty("accent", accent);
    m_dateButton->setIcon(AppIcons::icon(IconId::Calendar, accent ? C::Primary : C::TextSecondary, 16));
    m_dateButton->update();
}

QString TodayWidget::canonicalScopeKey(const QString& requested) const {
    const QString key = requested.trimmed();
    if (key == QLatin1String("today") || key == QLatin1String("tomorrow")
        || key == QLatin1String("next7") || key == QLatin1String("all")
        || key == QLatin1String("inbox"))
        return key;
    if (key.startsWith(QLatin1String("list:"))) {
        const QString id = key.mid(5);
        if (!isUuid(id) || !m_store) return QStringLiteral("inbox");
        for (const TaskList& list : m_store->lists()) {
            if (list.id != id) continue;
            if (list.archivedAtUtcMs > 0) return QStringLiteral("inbox");
            if (list.inbox) return QStringLiteral("inbox");
            return QStringLiteral("list:") + id;
        }
        return QStringLiteral("inbox");
    }
    return QStringLiteral("inbox");
}

void TodayWidget::restorePresentation(const QString& scopeKey, const QRect& geometry,
                                      bool showCompleted) {
    m_restoring = true;
    const QString canonical = canonicalScopeKey(scopeKey);
    bool blocked = false;
    if (canonical != m_scopeKey && m_ready && hasDraft()) {
        blocked = true;
    } else {
        m_scopeKey = canonical;
    }
    m_showCompleted = showCompleted;
    if (geometry.isValid()) {
        setGeometry(geometry);
        m_lastGeometry = this->geometry();
    }
    if (blocked) {
        showMessage(QStringLiteral("快添草稿尚未提交，请先回车提交或清空输入后再切换清单。"),
                    true);
    } else if (m_messageIsHint) {
        clearMessage();
    }
    updateHeader();
    updateQuickDateUi();
    refresh();
    m_lastGeometry = this->geometry();
    m_restoring = false;
}

QString TodayWidget::scopeKey() const {
    return m_scopeKey;
}

bool TodayWidget::showCompleted() const {
    return m_showCompleted;
}

void TodayWidget::setScopeInternal(const QString& canonical, bool notify) {
    if (canonical == m_scopeKey) return;
    m_scopeKey = canonical;
    clearMessage();
    updateHeader();
    updateQuickDateUi();
    refresh();
    if (notify && m_ready && !m_restoring) emit presentationChanged();
}

bool TodayWidget::requestScopeChange(const QString& key) {
    const QString canonical = canonicalScopeKey(key);
    if (canonical == m_scopeKey) return true;
    if (hasDraft()) {
        showMessage(QStringLiteral("快添草稿尚未提交，请先回车提交或清空输入后再切换清单。"),
                    true);
        m_quickAdd->setFocus(Qt::OtherFocusReason);
        return false;
    }
    setScopeInternal(canonical, true);
    return true;
}

void TodayWidget::showScopeMenu() {
    if (!m_scopeMenu || !m_store) return;
    if (m_scopeMenu->isVisible()) m_scopeMenu->hide();
    m_scopeMenu->clear();

    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("TodayScopeContent"));
    content->setAttribute(Qt::WA_StyledBackground, true);
    content->setAutoFillBackground(false);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);

    using C = ds::ColorToken;
    const auto color = [](C token) { return ThemeManager::instance().color(token).name(); };
    const QString menuBg = color(C::MenuBg);
    // 弹出菜单卡片由 PopupMenu 画 MenuBg；滚动内容与 viewport 也必须铺实体背景，
    // 透明子控件会在某些合成器上擦掉父层，形成空洞。
    content->setStyleSheet(QStringLiteral(
        "QWidget#TodayScopeContent{background:%1;}"
        "QToolButton#TodayScopeOption{background:transparent;border:1px solid transparent;"
        "border-radius:8px;padding:4px 10px;color:%2;text-align:left;}"
        "QToolButton#TodayScopeOption:hover{background:%3;}"
        "QToolButton#TodayScopeOption:checked{background:%4;color:%2;}"
        "QToolButton#TodayScopeOption:focus{border-color:%5;}"
        "QScrollArea#TodayScopeScroll{background:%1;border:0;}"
        "QScrollArea#TodayScopeScroll > QWidget{background:%1;}")
        .arg(menuBg, color(C::Text), color(C::Hover), color(C::Selection),
             color(C::FocusRing)));

    QToolButton* currentRow = nullptr;
    const auto addRow = [this, content, layout, &currentRow](const QString& key,
                                                             const QString& text,
                                                             const QIcon& icon) {
        auto* row = new QToolButton(content);
        row->setObjectName(QStringLiteral("TodayScopeOption"));
        row->setProperty("scopeKey", key);
        row->setText(text);
        row->setIcon(icon);
        row->setIconSize(QSize(18, 18));
        row->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        row->setCheckable(true);
        row->setChecked(key == m_scopeKey);
        row->setAutoRaise(true);
        row->setFocusPolicy(Qt::StrongFocus);
        row->setFixedHeight(34);
        row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        row->setAccessibleName(text);
        row->installEventFilter(this);
        connect(row, &QToolButton::clicked, this, [this, key]() {
            if (m_scopeMenu) m_scopeMenu->hide();
            requestScopeChange(key);
        });
        layout->addWidget(row);
        if (key == m_scopeKey) currentRow = row;
        return row;
    };

    addRow(QStringLiteral("today"), QStringLiteral("今天"), scopeIcon(QStringLiteral("today"), 18));
    addRow(QStringLiteral("tomorrow"), QStringLiteral("明天"), scopeIcon(QStringLiteral("tomorrow"), 18));
    addRow(QStringLiteral("next7"), QStringLiteral("最近7天"), scopeIcon(QStringLiteral("next7"), 18));
    addRow(QStringLiteral("all"), QStringLiteral("所有"), scopeIcon(QStringLiteral("all"), 18));

    auto* separator = new QFrame(content);
    separator->setObjectName(QStringLiteral("TodayScopeSeparator"));
    separator->setFixedHeight(1);
    separator->setStyleSheet(QStringLiteral("background:%1;border:0;")
                                 .arg(color(C::Divider)));
    layout->addWidget(separator);

    addRow(QStringLiteral("inbox"), scopeLabel(QStringLiteral("inbox")),
           scopeIcon(QStringLiteral("inbox"), 18));
    const QVector<TaskList> lists = m_store->lists();
    for (const TaskList& list : lists) {
        if (list.inbox || list.archivedAtUtcMs > 0) continue;
        if (list.id.isEmpty()) continue;
        addRow(QStringLiteral("list:") + list.id, list.name, listIconFor(list, 18));
    }

    content->adjustSize();
    const int contentHeight = qMax(36, content->sizeHint().height());

    auto* scroll = new QScrollArea(m_scopeMenu);
    scroll->setObjectName(QStringLiteral("TodayScopeScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setWidget(content);

    const QPoint anchorPoint = m_scopeButton->mapToGlobal(
        QPoint(0, m_scopeButton->height() + 4));
    const QRect available = availableGeometryAt(anchorPoint);
    const int chrome = 2 * (PopupMenu::shadowMargin() + 4);
    int maxScrollHeight = 460;
    if (available.isValid())
        maxScrollHeight = qMax(140, available.height() - chrome - 16);
    const int scrollHeight = qMin(contentHeight, maxScrollHeight);
    scroll->setFixedSize(kScopeMenuWidth, scrollHeight);

    auto* action = new QWidgetAction(m_scopeMenu);
    action->setDefaultWidget(scroll);
    m_scopeMenu->addAction(action);

    m_scopeMenu->ensurePolished();
    m_scopeMenu->adjustSize();
    const int margin = PopupMenu::shadowMargin();
    const QSize hint = m_scopeMenu->sizeHint();
    const int cardWidth = qMax(120, hint.width() - 2 * margin);
    const int cardHeight = qMax(60, hint.height() - 2 * margin);
    QPoint pos = anchorPoint;
    if (available.isValid()) {
        pos.setX(qBound(available.left(), pos.x(),
                        qMax(available.left(), available.right() - cardWidth + 1)));
        pos.setY(qBound(available.top(), pos.y(),
                        qMax(available.top(), available.bottom() - cardHeight + 1)));
    }
    m_scopeMenu->popup(pos);
    if (currentRow) {
        scroll->ensureWidgetVisible(currentRow, 0, 24);
        currentRow->setFocus(Qt::PopupFocusReason);
    }
}

void TodayWidget::showMoreMenu() {
    if (!m_moreMenu || !m_moreButton) return;
    m_moreMenu->ensurePolished();
    m_moreMenu->adjustSize();
    QPoint pos = m_moreButton->mapToGlobal(QPoint(0, m_moreButton->height() + 4));
    const int width = m_moreMenu->sizeHint().width();
    pos.setX(pos.x() + m_moreButton->width() - width);
    const QRect available = availableGeometryAt(pos);
    if (available.isValid()) {
        pos.setX(qBound(available.left(), pos.x(),
                        qMax(available.left(), available.right() - width + 1)));
        pos.setY(qMin(pos.y(), qMax(available.top(),
                                    available.bottom() - m_moreMenu->sizeHint().height() + 1)));
    }
    m_moreMenu->popup(pos);
}

void TodayWidget::openQuickDatePicker() {
    if (!m_dateButton) return;
    if (m_datePicker && m_datePicker->isVisible()) {
        m_datePicker->reject();
        return;
    }
    auto* picker = new DatePickerPopup(this);
    // 快添只提供可真正保存的字段；旧版弹层的“时间段”页在本流程不会写回，直接隐藏。
    if (auto* segment = picker->findChild<QWidget*>(QStringLiteral("DatePickerSegmentHost")))
        segment->hide();
    m_datePicker = picker;
    if (m_dateDraft.touched) {
        if (!m_dateDraft.cleared) {
            if (m_dateDraft.hasTime && m_dateDraft.dueAt.isValid())
                picker->setDateTime(m_dateDraft.dueAt);
            else if (m_dateDraft.allDayDate.isValid())
                picker->setAllDayDate(m_dateDraft.allDayDate);
            else
                picker->setHasDate(false);
            picker->setReminder(m_dateDraft.reminder);
            picker->setRecurrence(m_dateDraft.recurrence);
            picker->setPersistentReminder(m_dateDraft.continuous);
        } else {
            picker->setHasDate(false);
            picker->setRecurrence(QStringLiteral("none"));
            picker->setPersistentReminder(false);
        }
    } else {
        const QDate date = defaultScopeDate();
        if (date.isValid()) picker->setAllDayDate(date);
        else picker->setHasDate(false);
    }
    connect(picker, &QDialog::finished, this, [this, picker](int result) {
        if (m_datePicker == picker) m_datePicker.clear();
        const DatePickerPopup& state = *picker;
        if (result == QDialog::Accepted || state.cleared()) {
            m_dateDraft.touched = true;
            if (state.cleared()) {
                m_dateDraft.cleared = true;
                m_dateDraft.hasTime = false;
                m_dateDraft.allDayDate = QDate();
                m_dateDraft.dueAt = QDateTime();
                m_dateDraft.reminder = QDateTime();
                m_dateDraft.recurrence = QStringLiteral("none");
                m_dateDraft.continuous = false;
            } else {
                m_dateDraft.cleared = false;
                m_dateDraft.hasTime = state.hasTime();
                m_dateDraft.allDayDate = state.allDayDate();
                m_dateDraft.dueAt = state.dateTime();
                m_dateDraft.reminder = state.reminder();
                m_dateDraft.recurrence = state.recurrence().isEmpty()
                    ? QStringLiteral("none") : state.recurrence();
                m_dateDraft.continuous = state.persistentReminder();
            }
            if (m_messageIsHint) clearMessage();
            updateQuickDateUi();
        } else {
            updateQuickFocus();
        }
        scheduleBottomCheck();
    });
    connect(picker, &QDialog::finished, picker, &QObject::deleteLater);
    updateQuickFocus();
    picker->popupBelow(m_dateButton);
}

void TodayWidget::scheduleRefresh() {
    if (!m_ready) return;
    if (isVisible() && !m_refreshTimer.isActive()) m_refreshTimer.start(0);
}

void TodayWidget::refresh() {
    if (!m_store) return;
    m_today = toAppTime(appNow()).date();

    const QString canonical = canonicalScopeKey(m_scopeKey);
    if (canonical != m_scopeKey) {
        m_scopeKey = canonical;
        updateHeader();
        updateQuickDateUi();
        if (m_ready && !m_restoring) emit presentationChanged();
    } else {
        updateHeader();
        updateQuickDateUi();
    }

    bool isTime = false;
    const ViewSpec spec = viewSpecFor(m_scopeKey, m_store, m_showCompleted, &isTime);
    const QSet<QString> archived = m_store->archivedListIds();
    const QVector<Entity> entities = m_store->entities();

    QVector<Entity> pinned, past7, earlier, future, undated, completed;
    const QDate weekStart = m_today.addDays(-6);
    for (const Entity& entity : entities) {
        const bool completedTask = entity.kind == EntityKind::Task
            && entity.status == TaskStatus::Completed;
        if (completedTask) {
            if (!m_showCompleted) continue;
            if (completedVisibleInScope(entity, m_scopeKey, m_store, m_today, archived))
                completed.append(entity);
            continue;
        }
        if (!activeVisibleInScope(entity, m_scopeKey, m_store, m_today, archived)) continue;
        if (entity.kind == EntityKind::Note) {
            if (entity.pinnedAt.isValid()) pinned.append(entity);
            else undated.append(entity);
            continue;
        }
        if (entity.pinnedAt.isValid()) {
            pinned.append(entity);
            continue;
        }
        const QDate date = effectiveDate(entity);
        if (!date.isValid()) undated.append(entity);
        else if (date > m_today) future.append(entity);
        else if (date >= weekStart) past7.append(entity);
        else earlier.append(entity);
    }
    Q_UNUSED(isTime);

    sortPinned(&pinned);
    sortByDate(&past7);
    sortByDate(&earlier);
    sortByDate(&future);
    sortByCreated(&undated);
    sortCompleted(&completed);

    const QSignalBlocker blocker(m_tasks);
    m_checkPressId.clear();
    const int scroll = m_tasks->verticalScrollBar()->value();
    QTreeWidgetItem* current = m_tasks->currentItem();
    const QString currentId = current ? current->data(0, EntityIdRole).toString() : QString();
    m_tasks->clear();
    QTreeWidgetItem* reselect = nullptr;

    const QColor textColor = ThemeManager::instance().color(ds::ColorToken::Text);
    const QColor secondary = ThemeManager::instance().color(ds::ColorToken::TextSecondary);
    const QColor tertiary = ThemeManager::instance().color(ds::ColorToken::TextTertiary);
    const QColor overdue = ThemeManager::instance().color(ds::ColorToken::Overdue);

    const auto addSection = [&](const QString& key, const QString& title,
                                const QVector<Entity>& items) {
        if (items.isEmpty()) return;
        auto* section = new QTreeWidgetItem(m_tasks);
        section->setText(0, title);
        section->setText(1, QString::number(items.size()));
        section->setData(0, ItemKindRole, QStringLiteral("section"));
        section->setData(0, SectionKeyRole, key);
        section->setFlags(Qt::ItemIsEnabled);
        const bool expanded = !m_collapsedSections.contains(key);
        section->setIcon(0, chevronIcon(expanded));
        section->setFont(0, ds::qfont(ds::FontScene::ListSection));
        section->setFont(1, ds::qfont(ds::FontScene::MenuCaption));
        section->setForeground(0, textColor);
        section->setForeground(1, tertiary);
        section->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        section->setSizeHint(0, QSize(0, 28));
        section->setSizeHint(1, QSize(0, 28));
        section->setExpanded(expanded);
        for (const Entity& entity : items) {
            auto* item = new QTreeWidgetItem(section);
            const bool task = entity.kind == EntityKind::Task;
            const bool done = task && entity.status == TaskStatus::Completed;
            item->setText(0, entity.title);
            item->setText(1, task ? taskDateLabel(entity, m_today) : QString());
            item->setData(0, EntityIdRole, entity.id);
            item->setData(0, ItemKindRole, QStringLiteral("item"));
            item->setData(0, SectionKeyRole, key);
            if (!task)
                item->setIcon(0, AppIcons::icon(IconId::Note,
                                                ds::ColorToken::TextSecondary, 16));
            Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
            if (task) {
                flags |= Qt::ItemIsUserCheckable;
                item->setCheckState(0, done ? Qt::Checked : Qt::Unchecked);
            }
            item->setFlags(flags);
            QFont titleFont = ds::qfont(ds::FontScene::Body);
            if (done) titleFont.setStrikeOut(true);
            item->setFont(0, titleFont);
            item->setFont(1, ds::qfont(ds::FontScene::MenuCaption));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setForeground(0, done ? secondary : textColor);
            QColor rightColor = secondary;
            if (done || !task) {
                rightColor = tertiary;
            } else {
                const QDate date = effectiveDate(entity);
                if (date.isValid() && date < m_today) rightColor = overdue;
                else if (!date.isValid()) rightColor = tertiary;
            }
            item->setForeground(1, rightColor);
            const int rowHeight = qMax(38, QFontMetrics(titleFont).height() + 12);
            item->setSizeHint(0, QSize(0, rowHeight));
            item->setSizeHint(1, QSize(0, rowHeight));
            QString tipLine = task ? scheduleLabel(entity) : QStringLiteral("笔记");
            if (task && !done) {
                const QDate date = effectiveDate(entity);
                if (date.isValid() && date < m_today)
                    tipLine += QStringLiteral("（已过期 %1 天）").arg(date.daysTo(m_today));
            }
            const QString tip = QStringLiteral("<qt>%1<br>%2<br>双击打开</qt>")
                .arg(entity.title.toHtmlEscaped(), tipLine.toHtmlEscaped());
            item->setToolTip(0, tip);
            item->setToolTip(1, tip);
            if (!currentId.isEmpty() && entity.id == currentId) reselect = item;
        }
    };

    addSection(QStringLiteral("pinned"), QStringLiteral("已置顶"), pinned);
    addSection(QStringLiteral("past7"), QStringLiteral("过去7天"), past7);
    addSection(QStringLiteral("earlier"), QStringLiteral("更早"), earlier);
    addSection(QStringLiteral("future"), QStringLiteral("未来"), future);
    addSection(QStringLiteral("undated"), QStringLiteral("无日期"), undated);
    addSection(QStringLiteral("completed"), QStringLiteral("已完成"), completed);

    if (reselect) m_tasks->setCurrentItem(reselect);
    const bool empty = m_tasks->topLevelItemCount() == 0;
    m_tasks->setVisible(!empty);
    m_empty->setVisible(empty);
    m_tasks->verticalScrollBar()->setValue(scroll);
}

void TodayWidget::addTask() {
    if (!m_store) return;
    const QString title = m_quickAdd->text().trimmed();
    if (title.isEmpty()) return;
    const QString listId = defaultListId();
    QDate allDayDate;
    QDateTime dueAt;
    QDateTime reminderAt;
    QString recurrence = QStringLiteral("none");
    bool continuous = false;
    if (m_dateDraft.touched) {
        if (!m_dateDraft.cleared) {
            if (m_dateDraft.hasTime && m_dateDraft.dueAt.isValid())
                dueAt = m_dateDraft.dueAt;
            else if (m_dateDraft.allDayDate.isValid())
                allDayDate = m_dateDraft.allDayDate;
            reminderAt = m_dateDraft.reminder;
            recurrence = m_dateDraft.recurrence.isEmpty()
                ? QStringLiteral("none") : m_dateDraft.recurrence;
            continuous = m_dateDraft.continuous;
        }
    } else {
        allDayDate = defaultScopeDate();
    }
    const QString id = m_store->createTask(title, listId, QString(), QString(), allDayDate,
                                           QDateTime(), dueAt, reminderAt, recurrence, QDate(),
                                           QVector<QDateTime>(), continuous);
    if (id.isEmpty()) {
        const QString reason = m_store->lastError();
        showMessage(reason.isEmpty() ? QStringLiteral("未能添加任务，请重试。")
                                     : QStringLiteral("未能添加任务：%1").arg(reason),
                    false);
    } else {
        clearMessage();
        m_quickAdd->clear();
        m_dateDraft = QuickDateDraft();
        updateQuickDateUi();
        const Entity added = m_store->entity(id);
        const QSet<QString> archived = m_store->archivedListIds();
        if (!added.id.isEmpty()
            && !activeVisibleInScope(added, m_scopeKey, m_store, m_today, archived)) {
            showMessage(QStringLiteral("已添加任务，但当前范围不显示；可在「收集箱」查看。"),
                        true);
        }
    }
    m_quickAdd->setFocus(Qt::OtherFocusReason);
}

void TodayWidget::setTaskChecked(const QString& id, bool checked) {
    if (!m_store) return;
    const Entity current = m_store->entity(id);
    if (current.id.isEmpty()) {
        scheduleRefresh();
        return;
    }
    const QDate today = toAppTime(appNow()).date();
    const QSet<QString> archived = m_store->archivedListIds();
    bool allowed = false;
    if (current.kind == EntityKind::Task && !current.deleted) {
        if (checked) {
            allowed = current.status == TaskStatus::Active
                && activeVisibleInScope(current, m_scopeKey, m_store, today, archived);
        } else if (current.status == TaskStatus::Completed && m_showCompleted) {
            allowed = completedVisibleInScope(current, m_scopeKey, m_store, today, archived);
        }
    }
    if (!allowed) {
        scheduleRefresh();
        return;
    }
    if (m_store->setCompleted(id, checked)) {
        clearMessage();
    } else {
        showMessage(QStringLiteral("未能更新任务状态，请重试。"), false);
        scheduleRefresh();
    }
}

void TodayWidget::repositionGrip() {
    if (!m_grip) return;
    const int x = qMax(0, width() - kShadowMargin - m_grip->width() - 2);
    const int y = qMax(0, height() - kShadowMargin - m_grip->height() - 2);
    m_grip->move(x, y);
    m_grip->raise();
}

void TodayWidget::handleGeometryChanged() {
    if (!m_ready || m_restoring || m_applyingFlags) return;
    const QRect current = geometry();
    if (current == m_lastGeometry) return;
    m_lastGeometry = current;
    emit presentationChanged();
}

void TodayWidget::applyWindowFlags(bool raised) {
    if (m_applyingFlags) return;
    m_applyingFlags = true;
    const bool visible = isVisible();
    const QRect rect = geometry();
    Qt::WindowFlags flags = Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
    if (!raised) flags |= Qt::WindowStaysOnBottomHint;
    setWindowFlags(flags);
    setGeometry(rect);
    m_lastGeometry = geometry();
    if (visible) show();
    m_applyingFlags = false;
}

void TodayWidget::raiseTemporarily() {
    if (!m_temporaryRaised) {
        m_temporaryRaised = true;
        applyWindowFlags(true);
    }
    if (!isVisible()) show();
    raise();
    activateWindow();
}

bool TodayWidget::popupOpen() const {
    if (m_scopeMenu && m_scopeMenu->isVisible()) return true;
    if (m_moreMenu && m_moreMenu->isVisible()) return true;
    if (m_datePicker && m_datePicker->isVisible()) return true;
    return false;
}

void TodayWidget::scheduleBottomCheck() {
    QTimer::singleShot(0, this, [this]() {
        if (!m_ready || !isVisible() || m_applyingFlags || !m_temporaryRaised) return;
        if (isActiveWindow() || popupOpen()) return;
        m_temporaryRaised = false;
        applyWindowFlags(false);
    });
}

void TodayWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_applyingFlags) refresh();
    m_dayTimer.start(60000);
}

void TodayWidget::hideEvent(QHideEvent* event) {
    m_dayTimer.stop();
    m_refreshTimer.stop();
    if (m_temporaryRaised && !m_applyingFlags) {
        m_temporaryRaised = false;
        applyWindowFlags(false);
    }
    QWidget::hideEvent(event);
}

void TodayWidget::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && !m_applyingFlags) {
        if (!isActiveWindow() && m_temporaryRaised) scheduleBottomCheck();
    }
}

void TodayWidget::closeEvent(QCloseEvent* event) {
    if (m_datePicker && m_datePicker->isVisible()) m_datePicker->reject();
    if (m_scopeMenu && m_scopeMenu->isVisible()) m_scopeMenu->hide();
    if (m_moreMenu && m_moreMenu->isVisible()) m_moreMenu->hide();
    QWidget::closeEvent(event);
    if (event->isAccepted()) emit closed();
}

void TodayWidget::moveEvent(QMoveEvent* event) {
    QWidget::moveEvent(event);
    handleGeometryChanged();
}

void TodayWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    repositionGrip();
    handleGeometryChanged();
}

void TodayWidget::paintEvent(QPaintEvent*) {
    if (m_shadow.isNull()) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const int sourceCuts[] = {0, 40, m_shadow.width() - 40, m_shadow.width()};
    const int targetX[] = {0, 40, width() - 40, width()};
    const int targetY[] = {0, 40, height() - 40, height()};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const QRect target(targetX[column], targetY[row],
                               targetX[column + 1] - targetX[column],
                               targetY[row + 1] - targetY[row]);
            const QRectF source(sourceCuts[column], sourceCuts[row],
                                sourceCuts[column + 1] - sourceCuts[column],
                                sourceCuts[row + 1] - sourceCuts[row]);
            if (!target.isEmpty()) painter.drawImage(target, m_shadow, source);
        }
    }
}

void TodayWidget::beginWindowDrag(QMouseEvent* event) {
    if (!event || event->button() != Qt::LeftButton) return;
    m_draggingWindow = true;
    m_dragPressGlobal = event->globalPos();
    m_dragStartPos = window()->frameGeometry().topLeft();
}

void TodayWidget::continueWindowDrag(QMouseEvent* event) {
    if (!m_draggingWindow || !event || !(event->buttons() & Qt::LeftButton)) return;
    window()->move(m_dragStartPos + event->globalPos() - m_dragPressGlobal);
}

void TodayWidget::endWindowDrag() {
    m_draggingWindow = false;
}

void TodayWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        beginWindowDrag(event);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void TodayWidget::mouseMoveEvent(QMouseEvent* event) {
    if (m_draggingWindow && (event->buttons() & Qt::LeftButton)) {
        continueWindowDrag(event);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void TodayWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (m_draggingWindow && event->button() == Qt::LeftButton) {
        endWindowDrag();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

bool TodayWidget::eventFilter(QObject* watched, QEvent* event) {
    if (m_tasks && watched == m_tasks->viewport()
        && (event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::MouseButtonRelease
            || event->type() == QEvent::MouseButtonDblClick)) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton)
            return QWidget::eventFilter(watched, event);
        QTreeWidgetItem* item = m_tasks->itemAt(mouse->pos());
        const bool checkableItem = item
            && item->data(0, ItemKindRole).toString() == QLatin1String("item")
            && item->flags().testFlag(Qt::ItemIsUserCheckable);
        const QRect box = checkableItem ? rowIconRect(m_tasks->visualItemRect(item)) : QRect();
        if (event->type() == QEvent::MouseButtonPress) {
            if (checkableItem && box.adjusted(-4, -4, 4, 4).contains(mouse->pos())) {
                m_checkPressId = item->data(0, EntityIdRole).toString();
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            if (!m_checkPressId.isEmpty()) {
                const QString pressed = m_checkPressId;
                m_checkPressId.clear();
                if (checkableItem && box.adjusted(-4, -4, 4, 4).contains(mouse->pos())
                    && item->data(0, EntityIdRole).toString() == pressed) {
                    item->setCheckState(0, item->checkState(0) == Qt::Checked
                                               ? Qt::Unchecked : Qt::Checked);
                }
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            if (checkableItem && box.adjusted(-4, -4, 4, 4).contains(mouse->pos()))
                return true;
        }
        return QWidget::eventFilter(watched, event);
    }
    if (watched == m_card || watched == m_header) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                beginWindowDrag(mouse);
                return true;
            }
        } else if (event->type() == QEvent::MouseMove) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (m_draggingWindow && (mouse->buttons() & Qt::LeftButton)) {
                continueWindowDrag(mouse);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (m_draggingWindow && mouse->button() == Qt::LeftButton) {
                endWindowDrag();
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    if (event->type() == QEvent::KeyPress) {
        QToolButton* row = qobject_cast<QToolButton*>(watched);
        if (row && row->objectName() == QLatin1String("TodayScopeOption")) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
                if (m_scopeMenu) {
                    const auto rows = m_scopeMenu->findChildren<QToolButton*>(
                        QStringLiteral("TodayScopeOption"));
                    const int index = rows.indexOf(row);
                    if (index >= 0 && !rows.isEmpty()) {
                        const int delta = key->key() == Qt::Key_Down ? 1 : -1;
                        rows.at((index + delta + rows.size()) % rows.size())
                            ->setFocus(Qt::PopupFocusReason);
                    }
                }
                return true;
            }
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter
                || key->key() == Qt::Key_Space) {
                row->click();
                return true;
            }
            if (key->key() == Qt::Key_Escape) {
                if (m_scopeMenu) m_scopeMenu->hide();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

}  // namespace kl
