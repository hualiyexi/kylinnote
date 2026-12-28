#include "NoteWidget.h"

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDate>
#include <QDialog>
#include <QEvent>
#include <QFocusEvent>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>
#include <QWidgetAction>
#include <QVBoxLayout>

#include "AppIcons.h"
#include "AttachmentWidget.h"
#include "ColorTheme.h"
#include "FormatToolbar.h"
#include "MarkdownEditor.h"
#include "NoteChecklist.h"
#include "NoteSchedulePopup.h"
#include "PopupMenu.h"
#include "ResizeGrip.h"
#include "ToastIsland.h"
#include "TitleBar.h"
#include "design/ThemeManager.h"
#include "design/TypeSystem.h"
#include "../app/Branding.h"
#include "../app/TaskStore.h"
#include "../domain/ViewSpec.h"

namespace kl {
namespace {

bool isTaskOverdue(const Entity& task) {
    if (task.deleted || task.kind != EntityKind::Task || task.status != TaskStatus::Active)
        return false;
    const QDate date = effectiveDate(task);
    return date.isValid() && date < toAppTime(appNow()).date();
}

QIcon colorSwatchIcon(NoteColor color) {
    const auto spec = ColorTheme::spec(color);
    QPixmap pixmap(28, 28);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(spec.border), 0.8));
    painter.setBrush(QColor(spec.body));
    painter.drawRoundedRect(QRectF(1.5, 1.5, 11, 11), 3, 3);
    painter.end();
    return QIcon(pixmap);
}

QString colorActionObjectName(NoteColor color) {
    const auto spec = ColorTheme::spec(color);
    QString key = QString::fromLatin1(spec.key);
    if (!key.isEmpty()) key[0] = key.at(0).toUpper();
    return QStringLiteral("NoteColor") + key;
}

class NoteSwatchButton : public QToolButton {
public:
    explicit NoteSwatchButton(NoteColor color, QWidget* parent = nullptr)
        : QToolButton(parent), m_color(color) {
        setCheckable(true);
        setAutoRaise(true);
        setFixedSize(36, 36);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        const auto spec = ColorTheme::spec(color);
        const QString label = QString::fromUtf8(spec.label);
        setToolTip(label);
        setAccessibleName(label);
        setProperty("noteColor", ColorTheme::toInt(color));
    }
    NoteColor noteColor() const { return m_color; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const auto spec = ColorTheme::spec(m_color);
        const bool focused = hasFocus() || property("keyboardFocus").toBool();
        if (focused) {
            painter.setPen(QPen(ThemeManager::instance().color(ds::ColorToken::Primary), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 10, 10);
        }
        const QRectF swatch = QRectF(rect()).adjusted(2, 2, -2, -2);
        painter.setPen(QPen(QColor(spec.border), underMouse() || isDown() ? 1.4 : 1.0));
        painter.setBrush(QColor(spec.body));
        painter.drawRoundedRect(swatch, 8, 8);
        if (isChecked()) {
            const QRectF badge(20, 20, 13, 13);
            painter.setPen(QPen(QColor(spec.body), 1.0));
            painter.setBrush(ThemeManager::instance().color(ds::ColorToken::Primary));
            painter.drawEllipse(badge);
            painter.setPen(QPen(ThemeManager::instance().color(ds::ColorToken::OnPrimary), 1.8,
                                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF left(badge.left() + 3.4, badge.top() + 6.8);
            const QPointF middle(badge.left() + 5.6, badge.top() + 9.0);
            const QPointF right(badge.left() + 9.8, badge.top() + 4.1);
            painter.drawLine(left, middle);
            painter.drawLine(middle, right);
        }
    }
    void enterEvent(QEvent* event) override {
        QToolButton::enterEvent(event);
        update();
    }
    void leaveEvent(QEvent* event) override {
        QToolButton::leaveEvent(event);
        update();
    }

private:
    NoteColor m_color;
};

}  // namespace

NoteWidget::NoteWidget(const Entity& task, QWidget* parent) : QWidget(parent), m_task(task) {
    setObjectName(QStringLiteral("NoteWidget"));
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_StyledBackground, false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    setAutoFillBackground(false);
    setMouseTracking(true);
    setMinimumSize(MinWidth, MinHeight);
    m_baseTitle = task.title;
    m_baseBody = task.body;
    m_layerBeforePin = task.layer == NoteLayer::OnTop ? NoteLayer::Normal : task.layer;
    m_loading = true;
    buildUi();
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(SaveDebounceMs);
    connect(&m_saveTimer, &QTimer::timeout, this, [this]() {
        if (m_pending || m_titleDirty || m_bodyDirty || (m_saveFailed && !m_conflict))
            emit saveRequested(this);
    });
    m_desktopTimer.setSingleShot(true);
    m_desktopTimer.setInterval(SaveDebounceMs);
    connect(&m_desktopTimer, &QTimer::timeout, this, [this]() {
        if (m_desktopDirty || m_desktopFailed)
            emit desktopStateRequested(this);
    });
    m_dayTimer.setInterval(60000);
    connect(&m_dayTimer, &QTimer::timeout, this, [this]() { updateScheduleSummary(); });
    m_dayTimer.start();
    if (task.geometry.isValid())
        setGeometry(task.geometry);
    else
        resize(DefaultWidth, DefaultHeight);
    {
        const QSignalBlocker blocker(m_titleEdit);
        m_titleEdit->setText(m_task.title);
    }
    m_editor->setContent(m_task.body);
    applyPresentation();
    applyWindowFlags();
    m_loading = false;
    m_ready = true;
}

NoteWidget::~NoteWidget() = default;

void NoteWidget::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_titleBar = new TitleBar(this);
    root->addWidget(m_titleBar);
    connect(m_titleBar, &TitleBar::closeClicked, this, [this]() { emit closeRequested(this); });
    connect(m_titleBar, &TitleBar::colorClicked, this, &NoteWidget::showColorMenu);
    connect(m_titleBar, &TitleBar::pinClicked, this, &NoteWidget::togglePin);

    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("NoteHeader"));
    auto* titleRow = new QHBoxLayout(m_header);
    titleRow->setContentsMargins(14, 3, 14, 0);
    titleRow->setSpacing(0);
    m_titleEdit = new QLineEdit(m_header);
    m_titleEdit->setObjectName(QStringLiteral("NoteTitleEdit"));
    m_titleEdit->setFrame(false);
    m_titleEdit->setPlaceholderText(QStringLiteral("标题"));
    m_titleEdit->setMaxLength(500);
    m_titleEdit->setFixedHeight(24);
    m_titleEdit->setTextMargins(0, 0, 0, 0);
    m_titleEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QFont titleFont = ds::qfont(ds::FontScene::Base);
    titleFont.setWeight(QFont::DemiBold);
    m_titleEdit->setFont(titleFont);
    m_titleEdit->installEventFilter(this);
    titleRow->addWidget(m_titleEdit, 1, Qt::AlignTop);
    connect(m_titleEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (m_loading)
            return;
        m_task.title = text;
        m_titleDirty = (text != m_baseTitle);
        if (!m_titleDirty && !m_bodyDirty) {
            m_pending = false;
            m_saveTimer.stop();
            if (m_saveFailed && !m_conflict)
                setSaveFailed(false);
        } else {
            scheduleSave();
        }
        updateWindowTitle();
    });
    root->addWidget(m_header);

    auto* bodyHost = new QWidget(this);
    bodyHost->setObjectName(QStringLiteral("NoteBodyHost"));
    auto* bodyLayout = new QVBoxLayout(bodyHost);
    // 逐行加号需在正文左侧留出独立空间（>=18px），不随本任务移除。
    bodyLayout->setContentsMargins(18, 3, 14, 0);
    bodyLayout->setSpacing(0);
    m_editor = new MarkdownEditor(bodyHost);
    m_editor->setCompact(true);
    m_editor->setMinimumHeight(0);
    m_editor->textEditor()->setMinimumHeight(0);
    m_editor->textEditor()->setPlaceholderText(QStringLiteral("写下说明…"));
    m_editor->textEditor()->installEventFilter(this);
    bodyLayout->addWidget(m_editor);
    root->addWidget(bodyHost, 1);
    connect(m_editor, &MarkdownEditor::internalLinkActivated, this, &NoteWidget::taskOpenRequested);
    connect(m_editor, &MarkdownEditor::contentChanged, this, [this]() {
        if (m_loading)
            return;
        m_task.body = m_editor->content();
        m_bodyDirty = (m_task.body != m_baseBody);
        if (!m_titleDirty && !m_bodyDirty) {
            m_pending = false;
            m_saveTimer.stop();
            if (m_saveFailed && !m_conflict)
                setSaveFailed(false);
        } else {
            scheduleSave();
        }
    });
    connect(m_editor, &MarkdownEditor::checklistRequested, this, [this]() {
        if (m_editor)
            m_editor->applyFormat(MarkdownEditor::FormatAction::Checklist);
    });
    connect(m_editor, &MarkdownEditor::attachmentRequested, this, [this]() {
        if (m_attachments)
            m_attachments->importFiles();
    });
    connect(m_editor, &MarkdownEditor::expandRequested, this, &NoteWidget::toggleExpanded);
    m_bubble = new SelectionBubble(m_editor, m_editor->textEditor());

    m_checklist = new NoteChecklist(this);
    auto* listLayout = new QVBoxLayout;
    listLayout->setContentsMargins(18, 0, 14, 0);
    listLayout->setSpacing(0);
    listLayout->addWidget(m_checklist);
    root->addLayout(listLayout);
    connect(m_checklist, &NoteChecklist::itemToggled, this, [this](int index, bool done) {
        emit checklistToggled(id(), index, done);
    });

    m_attachments = new AttachmentWidget(nullptr, this);
    m_attachments->setCompact(true);
    root->addWidget(m_attachments);

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(14, 0, 10, 8);
    footer->setSpacing(2);
    auto* footerInfo = new QVBoxLayout;
    footerInfo->setContentsMargins(0, 0, 0, 0);
    footerInfo->setSpacing(1);
    m_schedule = new QPushButton(this);
    m_schedule->setObjectName(QStringLiteral("NoteScheduleButton"));
    m_schedule->setFlat(true);
    m_schedule->setCursor(Qt::PointingHandCursor);
    m_schedule->setFocusPolicy(Qt::TabFocus);
    m_schedule->setIconSize(QSize(12, 12));
    m_schedule->setFixedHeight(22);
    m_schedule->setMinimumWidth(0);
    m_schedule->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_schedule->setFont(ds::qfont(ds::FontScene::Caption));
    connect(m_schedule, &QPushButton::clicked, this, &NoteWidget::openSchedule);
    footerInfo->addWidget(m_schedule);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("NoteStatus"));
    m_status->setTextFormat(Qt::PlainText);
    m_status->setFont(ds::qfont(ds::FontScene::Caption));
    m_status->setCursor(Qt::PointingHandCursor);
    m_status->installEventFilter(this);
    m_status->hide();
    footerInfo->addWidget(m_status);
    footer->addLayout(footerInfo, 1);

    m_formatButton = new QToolButton(this);
    m_formatButton->setObjectName(QStringLiteral("NoteFormatButton"));
    m_formatButton->setIcon(AppIcons::icon(IconId::Format));
    m_formatButton->setIconSize(QSize(15, 15));
    m_formatButton->setFixedSize(24, 24);
    m_formatButton->setFocusPolicy(Qt::TabFocus);
    m_formatButton->setCursor(Qt::PointingHandCursor);
    m_formatButton->setToolTip(QStringLiteral("格式与布局"));
    m_formatButton->setAccessibleName(QStringLiteral("格式与布局"));
    connect(m_formatButton, &QToolButton::clicked, this, &NoteWidget::showFormatPanel);
    footer->addWidget(m_formatButton, 0, Qt::AlignBottom);

    m_moreButton = new QToolButton(this);
    m_moreButton->setObjectName(QStringLiteral("NoteMoreButton"));
    m_moreButton->setIcon(AppIcons::icon(IconId::More));
    m_moreButton->setIconSize(QSize(16, 16));
    m_moreButton->setFixedSize(24, 24);
    m_moreButton->setFocusPolicy(Qt::TabFocus);
    m_moreButton->setCursor(Qt::PointingHandCursor);
    m_moreButton->setToolTip(QStringLiteral("更多操作"));
    m_moreButton->setAccessibleName(QStringLiteral("更多操作"));
    connect(m_moreButton, &QToolButton::clicked, this, &NoteWidget::showMoreMenu);
    footer->addWidget(m_moreButton, 0, Qt::AlignBottom);
    root->addLayout(footer);

    m_grip = new ResizeGrip(this);
    m_toast = new ToastIsland(this);
    m_toast->hide();

    auto* newShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+N")), this);
    newShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(newShortcut, &QShortcut::activated, this, &NoteWidget::requestNewNote);
    auto* completeShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+M")), this);
    completeShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(completeShortcut, &QShortcut::activated, this, [this]() { requestCompletion(true); });

    m_schedule->installEventFilter(this);
    m_formatButton->installEventFilter(this);
    m_moreButton->installEventFilter(this);
    m_titleBar->colorButton()->installEventFilter(this);
    m_titleBar->pinButton()->installEventFilter(this);
    m_titleBar->closeButton()->installEventFilter(this);
    buildMenus();

    QWidget* editorWidget = m_editor->textEditor();
    setTabOrder(m_titleEdit, editorWidget);
    setTabOrder(editorWidget, m_schedule);
    setTabOrder(m_schedule, m_formatButton);
    setTabOrder(m_formatButton, m_moreButton);
    setTabOrder(m_moreButton, m_titleBar->colorButton());
    setTabOrder(m_titleBar->colorButton(), m_titleBar->pinButton());
    setTabOrder(m_titleBar->pinButton(), m_titleBar->closeButton());
    setTabOrder(m_titleBar->closeButton(), m_titleEdit);
    m_titleBar->setHovered(false);
}

void NoteWidget::buildMenus() {
    m_colorMenu = new PopupMenu(this);
    m_colorMenu->setObjectName(QStringLiteral("NoteColorMenu"));
    m_colorMenu->setWindowTitle(QStringLiteral("便签颜色"));
    m_colorMenu->setAccessibleName(QStringLiteral("便签颜色"));
    m_colorMenu->installEventFilter(this);
    auto* tray = new QWidget(m_colorMenu);
    tray->setObjectName(QStringLiteral("NoteColorTray"));
    tray->setAttribute(Qt::WA_TranslucentBackground, true);
    tray->setAutoFillBackground(false);
    auto* trayLayout = new QGridLayout(tray);
    trayLayout->setContentsMargins(11, 9, 11, 9);
    trayLayout->setHorizontalSpacing(9);
    trayLayout->setVerticalSpacing(9);
    auto* group = new QActionGroup(m_colorMenu);
    group->setExclusive(true);
    for (int i = 0; i < ColorCount; ++i) {
        const NoteColor color = ColorTheme::fromInt(i);
        const auto spec = ColorTheme::spec(color);
        auto* swatch = new NoteSwatchButton(color, tray);
        QString key = QString::fromLatin1(spec.key);
        if (!key.isEmpty()) key[0] = key.at(0).toUpper();
        swatch->setObjectName(QStringLiteral("NoteColorSwatch") + key);
        swatch->installEventFilter(this);
        trayLayout->addWidget(swatch, i / 6, i % 6, Qt::AlignCenter);
        m_colorButtons.append(swatch);
        QAction* action = new QAction(colorSwatchIcon(color), QString::fromUtf8(spec.label), m_colorMenu);
        action->setObjectName(colorActionObjectName(color));
        action->setCheckable(true);
        action->setData(i);
        group->addAction(action);
        m_colorActions.append(action);
        connect(action, &QAction::triggered, this, [this, color]() {
            setColor(color);
            if (m_colorMenu) m_colorMenu->hide();
        });
        connect(swatch, &QToolButton::clicked, this, [this, color]() {
            setColor(color);
            if (m_colorMenu) m_colorMenu->hide();
        });
    }
    auto* colorAction = new QWidgetAction(m_colorMenu);
    colorAction->setObjectName(QStringLiteral("NoteColorPaletteAction"));
    colorAction->setDefaultWidget(tray);
    m_colorMenu->addAction(colorAction);
    connect(m_colorMenu, &QMenu::aboutToShow, this, [this, tray]() {
        if (m_titleBar)
            m_titleBar->setMenuOpen(true);
        syncColorChecks();
        m_colorFocusIndex = ColorTheme::toInt(m_task.color);
        tray->adjustSize();
    });
    connect(m_colorMenu, &QMenu::aboutToHide, this, [this]() {
        if (m_titleBar && m_titleBar->colorButton() &&
            (isActiveWindow() || QApplication::activeWindow() == this))
            m_titleBar->colorButton()->setFocus(Qt::PopupFocusReason);
        if (m_titleBar)
            m_titleBar->setMenuOpen(false);
    });

    m_moreMenu = new PopupMenu(this);
    m_moreMenu->setObjectName(QStringLiteral("NoteMoreMenu"));
    m_moreMenu->setFont(ds::qfont(ds::FontScene::Menu));
    QAction* newAction = m_moreMenu->addAction(AppIcons::icon(IconId::Add), QStringLiteral("新建"));
    newAction->setObjectName(QStringLiteral("NoteActionNew"));
    newAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+N")));
    connect(newAction, &QAction::triggered, this, &NoteWidget::requestNewNote);

    QAction* completeAction = m_moreMenu->addAction(AppIcons::icon(IconId::Done), QStringLiteral("完成"));
    completeAction->setObjectName(QStringLiteral("NoteActionComplete"));
    completeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+M")));
    connect(completeAction, &QAction::triggered, this, [this]() { requestCompletion(true); });
    m_moreMenu->addSeparator();

    QAction* openMain = m_moreMenu->addAction(AppIcons::icon(IconId::TaskList),
                                              QStringLiteral("打开主窗口"));
    openMain->setObjectName(QStringLiteral("NoteActionOpenMain"));
    connect(openMain, &QAction::triggered, this, [this]() {
        if (finishEditing())
            emit taskOpenRequested(QString());
    });

    QAction* trash = m_moreMenu->addAction(AppIcons::icon(IconId::Trash), QStringLiteral("移入回收站"));
    trash->setObjectName(QStringLiteral("NoteActionTrash"));
    connect(trash, &QAction::triggered, this, &NoteWidget::requestTrash);

    connect(m_moreMenu, &QMenu::aboutToShow, this, [this]() {
        if (m_titleBar)
            m_titleBar->setMenuOpen(true);
        for (QAction* action : m_moreMenu->actions()) {
            if (action->objectName() == QLatin1String("NoteActionComplete"))
                action->setEnabled(m_task.kind == EntityKind::Task && !m_task.completed && !m_task.deleted);
            else if (action->objectName() == QLatin1String("NoteActionTrash"))
                action->setEnabled(!m_task.deleted);
        }
    });
    connect(m_moreMenu, &QMenu::aboutToHide, this, [this]() {
        if (m_moreButton && m_moreButton->isEnabled() &&
            (isActiveWindow() || QApplication::activeWindow() == this))
            m_moreButton->setFocus(Qt::PopupFocusReason);
        if (m_titleBar)
            m_titleBar->setMenuOpen(false);
    });
}

void NoteWidget::applyPresentation() {
    if (!m_titleDirty && m_titleEdit->text() != m_task.title) {
        const QSignalBlocker blocker(m_titleEdit);
        m_titleEdit->setText(m_task.title);
    }
    if (!m_bodyDirty && m_editor->content() != m_task.body) {
        const bool wasLoading = m_loading;
        m_loading = true;
        m_editor->setContent(m_task.body);
        m_loading = wasLoading;
    }
    m_checklist->setItems(m_task.checklist);
    m_checklist->setVisible(!m_task.checklist.isEmpty() && !m_expanded);
    m_attachments->setVisible(!m_expanded);
    m_titleBar->setVisible(!m_expanded);
    m_header->setVisible(!m_expanded);
    updateColorPresentation();
    m_titleBar->setPinned(m_task.layer == NoteLayer::OnTop);
    updateWindowTitle();
    updateStatusDisplay();
    placeToast();
}

void NoteWidget::updateColorPresentation() {
    ColorTheme::apply(this, m_task.color);
    m_titleBar->setColorIndicator(m_task.color);
    m_checklist->setInkColor(QColor(ColorTheme::spec(m_task.color).text));
    if (m_grip)
        m_grip->setInkColor(QColor(ColorTheme::spec(m_task.color).barText));
    updateScheduleSummary();
    update();
}

void NoteWidget::updateScheduleSummary() {
    if (!m_schedule)
        return;
    const QDate today = toAppTime(appNow()).date();
    const QDate eff = effectiveDate(m_task);
    const bool overdue = isTaskOverdue(m_task);
    const int overdueDays = overdue && eff.isValid()
        ? int(qMax<qint64>(1, eff.daysTo(today))) : 0;

    QString full = scheduleLabel(m_task);
    if (m_task.reminderAt.isValid())
        full += QStringLiteral(" · 提醒 ") +
                toAppTime(m_task.reminderAt).toString(QStringLiteral("M月d日 HH:mm"));
    if (overdue)
        full = QStringLiteral("已逾期 %1 天 · %2").arg(overdueDays).arg(full);
    m_scheduleFullSummary = full;

    QString compact;
    if (overdue && eff.isValid()) {
        compact = QStringLiteral("已逾期 %1 天 · %2")
                      .arg(overdueDays).arg(eff.toString(QStringLiteral("M月d日")));
    } else if (m_task.allDayDate.isValid()) {
        compact = m_task.allDayDate.toString(QStringLiteral("M月d日"));
        if (m_task.allDayEndDate.isValid() && m_task.allDayEndDate != m_task.allDayDate)
            compact += QStringLiteral("–") + m_task.allDayEndDate.toString(QStringLiteral("M月d日"));
    } else if (m_task.startAt.isValid() && m_task.dueAt.isValid()) {
        const QDateTime start = toAppTime(m_task.startAt);
        const QDateTime due = toAppTime(m_task.dueAt);
        if (start.date() == due.date())
            compact = start.toString(QStringLiteral("M月d日 HH:mm")) + QStringLiteral("–") +
                      due.toString(QStringLiteral("HH:mm"));
        else
            compact = start.toString(QStringLiteral("M月d日")) + QStringLiteral("–") +
                      due.toString(QStringLiteral("M月d日"));
    } else if (m_task.dueAt.isValid()) {
        compact = toAppTime(m_task.dueAt).toString(QStringLiteral("M月d日 HH:mm"));
    } else if (m_task.startAt.isValid()) {
        compact = toAppTime(m_task.startAt).toString(QStringLiteral("M月d日 HH:mm"));
    } else if (m_task.reminderAt.isValid()) {
        compact = QStringLiteral("提醒 ") +
                  toAppTime(m_task.reminderAt).toString(QStringLiteral("M月d日 HH:mm"));
    } else {
        compact = scheduleLabel(m_task);
    }
    m_scheduleCompactSummary = compact;
    m_schedule->setToolTip(full + QStringLiteral("\n点击设置日期、时间与提醒"));
    m_schedule->setAccessibleName(QStringLiteral("日期与提醒：%1").arg(full));
    if (m_schedule->property("overdue").toBool() != overdue) {
        m_schedule->setProperty("overdue", overdue);
        polish(m_schedule);
    }
    const QColor iconColor = overdue
        ? ThemeManager::instance().color(ds::ColorToken::Danger)
        : QColor(ColorTheme::spec(m_task.color).barText);
    m_schedule->setIcon(AppIcons::icon(AppIcons::iconName(IconId::Calendar), iconColor, 12));
    updateScheduleElision();
}

void NoteWidget::updateScheduleElision() {
    if (!m_schedule)
        return;
    m_schedule->ensurePolished();
    const int iconWidth = m_schedule->icon().isNull() ? 0 :
                          m_schedule->iconSize().width() + 4;
    const int available = m_schedule->width() - 8 - iconWidth;
    QString display = m_scheduleCompactSummary;
    if (available > 0 && m_schedule->fontMetrics().horizontalAdvance(display) > available)
        display = m_schedule->fontMetrics().elidedText(display, Qt::ElideRight, qMax(0, available));
    if (m_schedule->text() != display)
        m_schedule->setText(display);
}

QString NoteWidget::scheduleSummary() const {
    return m_scheduleFullSummary;
}

void NoteWidget::updateStatusDisplay() {
    if (!m_status)
        return;
    const bool visible = m_saveFailed || m_desktopFailed;
    if (!visible) {
        m_status->clear();
        m_status->hide();
        m_status->setProperty("retryable", false);
        polish(m_status);
        return;
    }
    m_status->setText(m_saveMessage.isEmpty() ? QStringLiteral("保存失败，内容仍在，点击重试")
                                              : m_saveMessage);
    m_status->setVisible(true);
    m_status->setProperty("retryable", true);
    m_status->setToolTip(m_conflict ? QStringLiteral("点击处理冲突") : QStringLiteral("点击重试保存"));
    polish(m_status);
}

void NoteWidget::setStatusMessage(const QString& message, bool retryable) {
    if (!m_status)
        return;
    m_status->setText(message);
    m_status->setVisible(!message.isEmpty());
    m_status->setProperty("retryable", retryable);
    polish(m_status);
}

void NoteWidget::updateWindowTitle() {
    const QString title = m_titleDirty ? m_titleEdit->text() : m_task.title;
    setWindowTitle(title + QStringLiteral(" — ") + Branding::displayName());
}

void NoteWidget::polish(QWidget* widget) {
    if (!widget || !widget->style())
        return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

void NoteWidget::setStore(TaskStore* store) {
    if (m_store != store) {
        if (m_store)
            disconnect(m_store, nullptr, this, nullptr);
        m_store = store;
        m_editor->setStore(store);
        if (m_store) {
            connect(m_store, &TaskStore::taskChanged, this, [this](QString changedId) {
                if (m_store && changedId == id())
                    applyTask(m_store->entity(id()));
            });
            connect(m_store, &TaskStore::tasksReset, this, [this]() {
                if (m_store)
                    applyTask(m_store->entity(id()));
            });
            connect(m_store, &TaskStore::attachmentsChanged, this, [this](QString changedId) {
                if (changedId == id())
                    refreshAttachments();
            });
        }
        applyPresentation();
    }
    m_attachments->setStore(store);
    m_attachments->setTask(id());
}

void NoteWidget::refreshAttachments() {
    m_attachments->refresh();
}

void NoteWidget::applyTask(const Entity& task) {
    if (m_loading)
        return;
    const NoteLayer previousLayer = m_task.layer;
    const bool hadDesktopDirty = m_desktopDirty;
    const NoteColor localColor = m_task.color;
    const NoteLayer localLayer = m_task.layer;
    const int localZ = m_task.zOrder;
    const QRect localGeometry = m_task.geometry;

    bool titleConflict = false;
    bool bodyConflict = false;
    if (m_titleDirty) {
        const QString base = m_baseTitle.trimmed();
        const QString current = task.title.trimmed();
        const QString draft = m_titleEdit->text().trimmed();
        if (current == base) {
            // 其他字段变化，标题无外部修改。
        } else if (current == draft) {
            m_baseTitle = task.title;
        } else {
            titleConflict = true;
        }
    } else {
        m_baseTitle = task.title;
    }
    if (m_bodyDirty) {
        const QString draft = m_editor->content();
        if (task.body == m_baseBody) {
            // 其他字段变化，正文无外部修改。
        } else if (task.body == draft) {
            m_baseBody = task.body;
        } else {
            bodyConflict = true;
        }
    } else {
        m_baseBody = task.body;
    }

    const QString titleDraft = m_titleDirty ? m_titleEdit->text() : QString();
    const QString bodyDraft = m_bodyDirty ? m_editor->content() : QString();

    m_loading = true;
    m_task = task;
    if (m_titleDirty)
        m_task.title = titleDraft;
    if (m_bodyDirty)
        m_task.body = bodyDraft;
    if (hadDesktopDirty) {
        m_task.color = localColor;
        m_task.layer = localLayer;
        m_task.zOrder = localZ;
        m_task.geometry = localGeometry;
    }
    m_task.geometry = geometry();
    if (!m_titleDirty && m_titleEdit->text() != task.title) {
        const QSignalBlocker blocker(m_titleEdit);
        m_titleEdit->setText(task.title);
    }
    if (!m_bodyDirty && m_editor->content() != task.body)
        m_editor->setContent(task.body);
    if (!hadDesktopDirty && previousLayer != m_task.layer) {
        if (m_task.layer != NoteLayer::OnTop) {
            m_layerBeforePin = m_task.layer;
        } else if (previousLayer != NoteLayer::OnTop) {
            m_layerBeforePin = previousLayer;
        }
    }
    if (titleConflict || bodyConflict) {
        m_conflict = true;
        m_saveFailed = true;
        m_pending = true;
        m_saveMessage = QStringLiteral("网页已更新此内容，本地草稿已保留");
        m_saveTimer.stop();
    } else if (m_conflict) {
        m_conflict = false;
        if (m_saveMessage.contains(QStringLiteral("网页已更新"))) {
            m_saveFailed = false;
            m_saveMessage.clear();
        }
    }
    applyPresentation();
    if (previousLayer != m_task.layer)
        applyWindowFlags();
    m_loading = false;
    if (!m_conflict && m_pending && (m_titleDirty || m_bodyDirty))
        scheduleSave();
}

Entity NoteWidget::snapshot() const {
    Entity task = m_task;
    task.geometry = geometry();
    if (m_titleDirty)
        task.title = m_titleEdit->text();
    if (m_bodyDirty)
        task.body = m_editor->content();
    return task;
}

QString NoteWidget::draftTitle() const {
    return m_titleEdit ? m_titleEdit->text() : m_task.title;
}

QString NoteWidget::draftBody() const {
    return m_editor ? m_editor->content() : m_task.body;
}

bool NoteWidget::conflictsWith(const Entity& current) const {
    if (m_titleDirty) {
        const QString base = m_baseTitle.trimmed();
        const QString cur = current.title.trimmed();
        const QString draft = m_titleEdit->text().trimmed();
        if (cur != base && cur != draft)
            return true;
    }
    if (m_bodyDirty) {
        const QString draft = m_editor->content();
        if (current.body != m_baseBody && current.body != draft)
            return true;
    }
    return false;
}

void NoteWidget::applySaved(const Entity& task) {
    const bool keepDesktop = m_desktopDirty;
    const NoteColor localColor = m_task.color;
    const NoteLayer localLayer = m_task.layer;
    const int localZ = m_task.zOrder;
    const NoteLayer previousLayer = m_task.layer;
    m_saveTimer.stop();
    m_titleDirty = false;
    m_bodyDirty = false;
    m_pending = false;
    m_conflict = false;
    m_saveFailed = false;
    if (!m_desktopFailed)
        m_saveMessage.clear();
    m_baseTitle = task.title;
    m_baseBody = task.body;
    m_loading = true;
    m_task = task;
    if (keepDesktop) {
        m_task.color = localColor;
        m_task.layer = localLayer;
        m_task.zOrder = localZ;
    }
    m_task.geometry = geometry();
    {
        const QSignalBlocker blocker(m_titleEdit);
        if (m_titleEdit->text() != m_task.title)
            m_titleEdit->setText(m_task.title);
    }
    if (m_editor->content() != m_task.body)
        m_editor->setContent(m_task.body);
    const bool changedLayer = previousLayer != m_task.layer;
    applyPresentation();
    if (changedLayer)
        applyWindowFlags();
    m_loading = false;
}

void NoteWidget::applyDesktopSaved() {
    m_desktopDirty = false;
    m_desktopTimer.stop();
    if (m_desktopFailed) {
        m_desktopFailed = false;
        if (!m_saveFailed)
            m_saveMessage.clear();
    }
    updateStatusDisplay();
}

void NoteWidget::setSaveFailed(bool failed) {
    if (failed) {
        if (m_conflict) {
            updateStatusDisplay();
            return;
        }
        m_saveFailed = true;
        m_saveMessage = QStringLiteral("保存失败，内容仍在，点击重试");
        m_pending = true;
        updateStatusDisplay();
        m_saveTimer.start(SaveRetryMs);
    } else {
        m_saveFailed = false;
        m_conflict = false;
        if (!m_desktopFailed)
            m_saveMessage.clear();
        updateStatusDisplay();
    }
}

void NoteWidget::reportSaveError(const QString& message) {
    m_conflict = false;
    m_saveFailed = true;
    m_pending = true;
    m_saveMessage = message;
    updateStatusDisplay();
    m_saveTimer.start(SaveRetryMs);
}

void NoteWidget::reportConflict() {
    m_conflict = true;
    m_saveFailed = true;
    m_pending = true;
    m_saveMessage = QStringLiteral("网页已更新此内容，本地草稿已保留");
    m_saveTimer.stop();
    updateStatusDisplay();
}

void NoteWidget::reportDesktopSaveError(const QString& message) {
    m_desktopFailed = true;
    if (!m_saveFailed || m_saveMessage.isEmpty())
        m_saveMessage = message;
    updateStatusDisplay();
    m_desktopTimer.start(SaveRetryMs);
}

void NoteWidget::clearSaveError() {
    m_saveFailed = false;
    m_desktopFailed = false;
    m_conflict = false;
    m_saveMessage.clear();
    updateStatusDisplay();
}

bool NoteWidget::retrySave() {
    m_saveTimer.stop();
    if (m_desktopDirty || m_desktopFailed)
        emit desktopStateRequested(this);
    if (m_titleDirty || m_bodyDirty || m_pending) {
        m_pending = true;
        emit saveRequested(this);
    }
    return !m_saveFailed;
}

void NoteWidget::handleStatusClick() {
    if (m_conflict) {
        showConflictMenu();
        return;
    }
    retrySave();
}

bool NoteWidget::flush() {
    m_saveTimer.stop();
    if (m_titleDirty || m_bodyDirty || m_pending) {
        m_pending = true;
        emit saveRequested(this);
    }
    return !m_saveFailed;
}

void NoteWidget::beginTextSession() {
    if (!m_editSession.isEmpty() || !m_store || m_task.deleted)
        return;
    m_editSession = m_store->beginEditSession(id());
}

bool NoteWidget::endTextSession() {
    if (m_editSession.isEmpty())
        return true;
    if (!flush())
        return false;
    const QString session = m_editSession;
    if (!m_store || !m_store->endEditSession(session))
        return false;
    m_editSession.clear();
    return true;
}

void NoteWidget::maybeEndTextSession() {
    QWidget* focus = QApplication::focusWidget();
    if (focus && m_titleEdit &&
        (focus == m_titleEdit || m_titleEdit->isAncestorOf(focus)))
        return;
    if (focus && m_editor && m_editor->textEditor() &&
        (focus == m_editor->textEditor() || m_editor->textEditor()->isAncestorOf(focus)))
        return;
    endTextSession();
}

bool NoteWidget::finishEditing() {
    return flush() && endTextSession();
}

bool NoteWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_schedule && event->type() == QEvent::Resize)
        updateScheduleElision();
    if (event->type() == QEvent::KeyPress) {
        QKeyEvent* press = static_cast<QKeyEvent*>(event);
        const bool tabKey = press->key() == Qt::Key_Tab || press->key() == Qt::Key_Backtab;
        const bool backwards = press->key() == Qt::Key_Backtab ||
                               (press->modifiers() & Qt::ShiftModifier);
        QAbstractButton* keyButton = qobject_cast<QAbstractButton*>(watched);
        const bool focusNavHost = watched == m_titleEdit ||
            (m_editor && watched == m_editor->textEditor()) ||
            keyButton == m_schedule || keyButton == m_formatButton || keyButton == m_moreButton;
        if (tabKey && focusNavHost && m_titleBar && !m_titleBar->actionsVisible()) {
            m_titleBar->revealActions();
            return focusNextPrevChild(!backwards);
        }
        if (m_colorMenu &&
            (watched == m_colorMenu || m_colorButtons.contains(qobject_cast<QToolButton*>(watched)))) {
            if (handleColorMenuKey(static_cast<QKeyEvent*>(event)))
                return true;
        }
        QAbstractButton* button = qobject_cast<QAbstractButton*>(watched);
        const bool noteButton = button && (button == m_schedule || button == m_formatButton ||
                                           button == m_moreButton ||
                                           (m_titleBar && button->parentWidget() == m_titleBar));
        if (noteButton) {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) {
                if (button->isEnabled())
                    button->click();
                return true;
            }
        }
    }
    if (watched == m_titleEdit) {
        if (event->type() == QEvent::FocusIn) {
            beginTextSession();
        } else if (event->type() == QEvent::FocusOut) {
            QTimer::singleShot(0, this, [this]() { maybeEndTextSession(); });
        } else if (event->type() == QEvent::KeyPress) {
            QKeyEvent* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                if (m_editor && m_editor->textEditor()) {
                    QTextCursor cursor = m_editor->textEditor()->textCursor();
                    cursor.movePosition(QTextCursor::End);
                    m_editor->textEditor()->setTextCursor(cursor);
                    m_editor->textEditor()->setFocus(Qt::OtherFocusReason);
                }
                return true;
            }
            if (key->key() == Qt::Key_Escape && m_expanded) {
                setExpanded(false);
                return true;
            }
        }
    } else if (m_editor && watched == m_editor->textEditor()) {
        if (event->type() == QEvent::FocusIn) {
            beginTextSession();
        } else if (event->type() == QEvent::FocusOut) {
            QTimer::singleShot(0, this, [this]() { maybeEndTextSession(); });
        } else if (event->type() == QEvent::KeyPress) {
            QKeyEvent* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape && m_expanded) {
                setExpanded(false);
                return true;
            }
        }
    } else if (watched == m_status) {
        if (event->type() == QEvent::MouseButtonRelease) {
            QMouseEvent* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                handleStatusClick();
                return true;
            }
        }
    } else if (watched == m_formatPanel) {
        if (event->type() == QEvent::Hide || event->type() == QEvent::Close) {
            if (m_formatButton) {
                m_formatButton->setProperty("checked", false);
                polish(m_formatButton);
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool NoteWidget::focusNextPrevChild(bool next) {
    if (m_titleBar && !m_titleBar->actionsVisible())
        m_titleBar->revealActions();
    return QWidget::focusNextPrevChild(next);
}

void NoteWidget::scheduleSave() {
    if (m_loading)
        return;
    if (!m_titleDirty && !m_bodyDirty)
        return;
    m_pending = true;
    m_saveTimer.start(SaveDebounceMs);
}

void NoteWidget::scheduleDesktopSave() {
    if (m_loading || !m_ready)
        return;
    m_desktopDirty = true;
    m_desktopTimer.start(SaveDebounceMs);
}

void NoteWidget::setColor(NoteColor color) {
    color = ColorTheme::fromInt(ColorTheme::toInt(color));
    if (m_task.color == color)
        return;
    m_task.color = color;
    m_colorFocusIndex = ColorTheme::toInt(m_task.color);
    syncColorChecks();
    updateColorPresentation();
    scheduleDesktopSave();
}

void NoteWidget::syncColorChecks() {
    const int current = ColorTheme::toInt(m_task.color);
    for (int i = 0; i < m_colorActions.size(); ++i) {
        const QSignalBlocker blocker(m_colorActions.at(i));
        m_colorActions.at(i)->setChecked(i == current);
    }
    for (int i = 0; i < m_colorButtons.size(); ++i) {
        const QSignalBlocker blocker(m_colorButtons.at(i));
        m_colorButtons.at(i)->setChecked(i == current);
    }
    updateColorFocusRing();
}

void NoteWidget::updateColorFocusRing() {
    for (int i = 0; i < m_colorButtons.size(); ++i) {
        QToolButton* button = m_colorButtons.at(i);
        if (!button)
            continue;
        const bool focused = i == m_colorFocusIndex;
        if (button->property("keyboardFocus").toBool() != focused) {
            button->setProperty("keyboardFocus", focused);
            button->update();
        }
    }
}

void NoteWidget::setLayer(NoteLayer layer) {
    layer = layerFromInt(layerToInt(layer));
    const NoteLayer old = m_task.layer;
    if (old == layer) {
        if (m_titleBar)
            m_titleBar->setPinned(layer == NoteLayer::OnTop);
        return;
    }
    if (layer != NoteLayer::OnTop) {
        m_layerBeforePin = layer;
    } else if (old != NoteLayer::OnTop) {
        m_layerBeforePin = old;
    }
    if (m_layerBeforePin == NoteLayer::OnTop)
        m_layerBeforePin = NoteLayer::Normal;
    m_task.layer = layer;
    m_temporary = false;
    applyWindowFlags();
    if (m_titleBar)
        m_titleBar->setPinned(layer == NoteLayer::OnTop);
    scheduleDesktopSave();
    if (!m_loading) {
        if (layer == NoteLayer::OnTop)
            showToast(QStringLiteral("已置顶"));
        else if (old == NoteLayer::OnTop)
            showToast(QStringLiteral("已取消置顶"));
    }
}

void NoteWidget::togglePin() {
    if (isPinned()) {
        NoteLayer target = m_layerBeforePin;
        if (target == NoteLayer::OnTop)
            target = NoteLayer::Normal;
        setLayer(target);
    } else {
        m_layerBeforePin = m_task.layer;
        if (m_layerBeforePin == NoteLayer::OnTop)
            m_layerBeforePin = NoteLayer::Normal;
        setLayer(NoteLayer::OnTop);
    }
}

NoteLayer NoteWidget::cycleLayer() {
    setLayer(nextLayer(m_task.layer));
    return m_task.layer;
}

void NoteWidget::applyWindowFlags() {
    m_applyingFlags = true;
    const bool visible = isVisible();
    const QRect rect = geometry();
    Qt::WindowFlags flags = Qt::Tool | Qt::FramelessWindowHint;
    if (!m_temporary) {
        if (m_task.layer == NoteLayer::OnTop)
            flags |= Qt::WindowStaysOnTopHint;
        else if (m_task.layer == NoteLayer::OnDesktop)
            flags |= Qt::WindowStaysOnBottomHint;
    }
    setWindowFlags(flags);
    setGeometry(rect);
    if (visible)
        show();
    m_applyingFlags = false;
}

void NoteWidget::raiseTemporarily() {
    m_temporary = true;
    applyWindowFlags();
    show();
    raise();
    activateWindow();
}

void NoteWidget::focusEditor() {
    raiseTemporarily();
    if (m_editor) {
        m_editor->setPreview(false);
        m_editor->textEditor()->setFocus(Qt::OtherFocusReason);
    }
}

void NoteWidget::setExpanded(bool expanded) {
    if (m_expanded == expanded)
        return;
    m_expanded = expanded;
    if (m_titleBar)
        m_titleBar->setVisible(!expanded);
    if (m_header)
        m_header->setVisible(!expanded);
    if (m_checklist)
        m_checklist->setVisible(!expanded && !m_task.checklist.isEmpty());
    if (m_attachments)
        m_attachments->setVisible(!expanded);
    if (m_formatPanel && m_formatPanel->isVisible())
        m_formatPanel->hide();
    if (expanded && m_editor && m_editor->textEditor())
        m_editor->textEditor()->setFocus(Qt::OtherFocusReason);
    placeToast();
}

void NoteWidget::toggleExpanded() {
    setExpanded(!m_expanded);
}

void NoteWidget::reloadFromStore() {
    if (!m_store)
        return;
    const Entity current = m_store->entity(id());
    if (current.id.isEmpty())
        return;
    const bool keepDesktop = m_desktopDirty;
    const NoteColor localColor = m_task.color;
    const NoteLayer localLayer = m_task.layer;
    const int localZ = m_task.zOrder;
    const NoteLayer previousLayer = m_task.layer;
    m_saveTimer.stop();
    m_saveFailed = false;
    m_conflict = false;
    m_pending = false;
    m_titleDirty = false;
    m_bodyDirty = false;
    m_saveMessage.clear();
    m_baseTitle = current.title;
    m_baseBody = current.body;
    m_loading = true;
    m_task = current;
    if (keepDesktop) {
        m_task.color = localColor;
        m_task.layer = localLayer;
        m_task.zOrder = localZ;
    }
    m_task.geometry = geometry();
    {
        const QSignalBlocker blocker(m_titleEdit);
        m_titleEdit->setText(m_task.title);
    }
    m_editor->setContent(m_task.body);
    const bool changedLayer = previousLayer != m_task.layer;
    applyPresentation();
    if (changedLayer)
        applyWindowFlags();
    m_loading = false;
}

void NoteWidget::showConflictMenu() {
    if (!m_conflictMenu) {
        m_conflictMenu = new PopupMenu(this);
        m_conflictMenu->setObjectName(QStringLiteral("NoteConflictMenu"));
        QAction* keep = m_conflictMenu->addAction(QStringLiteral("保留本地草稿并覆盖网页内容"));
        keep->setObjectName(QStringLiteral("NoteConflictKeepLocal"));
        connect(keep, &QAction::triggered, this, &NoteWidget::resolveConflictKeepLocal);
        QAction* reload = m_conflictMenu->addAction(QStringLiteral("放弃本地草稿并重新载入"));
        reload->setObjectName(QStringLiteral("NoteConflictReload"));
        connect(reload, &QAction::triggered, this, &NoteWidget::reloadFromStore);
    }
    QPoint pos = m_status->mapToGlobal(QPoint(0, m_status->height() + 4));
    m_conflictMenu->popup(pos);
}

void NoteWidget::resolveConflictKeepLocal() {
    if (!m_store)
        return;
    const Entity current = m_store->entity(id());
    if (current.id.isEmpty())
        return;
    m_baseTitle = current.title;
    m_baseBody = current.body;
    m_conflict = false;
    m_saveFailed = false;
    m_saveMessage.clear();
    m_pending = true;
    updateStatusDisplay();
    flush();
}

void NoteWidget::showColorMenu() {
    if (!m_colorMenu)
        buildMenus();
    if (!m_colorMenu)
        return;
    syncColorChecks();
    m_colorFocusIndex = ColorTheme::toInt(m_task.color);
    QToolButton* anchor = m_titleBar ? m_titleBar->colorButton() : nullptr;
    QPoint pos = anchor ? anchor->mapToGlobal(QPoint(0, anchor->height() + 4))
                        : mapToGlobal(QPoint(width() - 40, 36));
    if (m_titleBar)
        m_titleBar->setMenuOpen(true);
    m_colorMenu->ensurePolished();
    if (auto* tray = m_colorMenu->findChild<QWidget*>(QStringLiteral("NoteColorTray")))
        tray->adjustSize();
    const int width = m_colorMenu->sizeHint().width();
    if (anchor) {
        const QPoint right = anchor->mapToGlobal(QPoint(anchor->width(), anchor->height() + 4));
        pos.setX(right.x() - width);
    }
    if (QScreen* screen = QGuiApplication::screenAt(pos)) {
        const QRect available = screen->availableGeometry();
        pos.setX(qBound(available.left(), pos.x(),
                        qMax(available.left(), available.right() - width + 1)));
    }
    m_colorMenu->popup(pos);
    updateColorFocusRing();
    QTimer::singleShot(0, this, [this]() {
        if (!m_colorMenu || !m_colorMenu->isVisible())
            return;
        if (m_colorFocusIndex >= 0 && m_colorFocusIndex < m_colorButtons.size())
            m_colorButtons.at(m_colorFocusIndex)->setFocus(Qt::PopupFocusReason);
        updateColorFocusRing();
    });
}

bool NoteWidget::handleColorMenuKey(QKeyEvent* event) {
    if (!m_colorMenu || m_colorButtons.isEmpty())
        return false;
    const int count = m_colorButtons.size();
    const int columns = 6;
    const int key = event->key();
    if (key == Qt::Key_Escape) {
        m_colorMenu->hide();
        return true;
    }
    int index = m_colorFocusIndex;
    if (index < 0 || index >= count)
        index = ColorTheme::toInt(m_task.color);
    if (key == Qt::Key_Left || key == Qt::Key_Right) {
        const int delta = key == Qt::Key_Left ? -1 : 1;
        m_colorFocusIndex = (index + delta + count) % count;
        updateColorFocusRing();
        m_colorButtons.at(m_colorFocusIndex)->setFocus(Qt::PopupFocusReason);
        return true;
    }
    if (key == Qt::Key_Up || key == Qt::Key_Down) {
        const int rows = (count + columns - 1) / columns;
        const int row = index / columns;
        const int col = index % columns;
        const int nextRow = (row + (key == Qt::Key_Up ? rows - 1 : 1)) % rows;
        int next = nextRow * columns + col;
        if (next >= count)
            next = (nextRow - 1) * columns + col;
        if (next >= 0 && next < count) {
            m_colorFocusIndex = next;
            updateColorFocusRing();
            m_colorButtons.at(m_colorFocusIndex)->setFocus(Qt::PopupFocusReason);
        }
        return true;
    }
    if (key == Qt::Key_Home || key == Qt::Key_End) {
        m_colorFocusIndex = key == Qt::Key_Home ? 0 : count - 1;
        updateColorFocusRing();
        m_colorButtons.at(m_colorFocusIndex)->setFocus(Qt::PopupFocusReason);
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) {
        setColor(ColorTheme::fromInt(index));
        m_colorMenu->hide();
        return true;
    }
    return false;
}
void NoteWidget::showMoreMenu() {
    if (!m_moreMenu)
        buildMenus();
    if (!m_moreMenu || !m_moreButton)
        return;
    QPoint pos = m_moreButton->mapToGlobal(QPoint(0, m_moreButton->height() + 4));
    const int width = m_moreMenu->sizeHint().width();
    pos.setX(pos.x() + m_moreButton->width() - width);
    if (QScreen* screen = QGuiApplication::screenAt(pos)) {
        const QRect available = screen->availableGeometry();
        pos.setX(qBound(available.left(), pos.x(),
                        qMax(available.left(), available.right() - width + 1)));
    }
    if (m_titleBar)
        m_titleBar->setMenuOpen(true);
    m_moreMenu->popup(pos);
}

void NoteWidget::showFormatPanel() {
    if (!m_editor)
        return;
    if (!m_formatPanel) {
        m_formatPanel = new FormatPanel(m_editor, this);
        m_formatPanel->installEventFilter(this);
    }
    if (m_formatPanel->isVisible()) {
        m_formatPanel->hide();
        return;
    }
    if (m_formatButton) {
        m_formatButton->setProperty("checked", true);
        polish(m_formatButton);
    }
    m_formatPanel->popupAbove(m_formatButton);
    if (!m_formatPanel->isVisible() && m_formatButton) {
        m_formatButton->setProperty("checked", false);
        polish(m_formatButton);
    }
}

void NoteWidget::openSchedule() {
    if (!m_store)
        return;
    if (!flush())
        return;
    if (!editNoteSchedule(m_schedule, m_store, id()))
        return;
    const auto popups = findChildren<NoteSchedulePopup*>();
    for (NoteSchedulePopup* popup : popups) {
        if (popup && popup->isVisible()) {
            connect(popup, &QDialog::finished, this, [this]() {
                if (m_schedule && (isActiveWindow() || QApplication::activeWindow() == this))
                    m_schedule->setFocus(Qt::PopupFocusReason);
            });
            break;
        }
    }
    updateScheduleSummary();
}

void NoteWidget::requestCompletion(bool checked) {
    if (m_task.kind != EntityKind::Task || m_task.deleted)
        return;
    if (!finishEditing())
        return;
    emit completionRequested(id(), checked);
}

void NoteWidget::requestNewNote() {
    emit newNoteRequested();
}

void NoteWidget::requestTrash() {
    if (!finishEditing())
        return;
    emit trashRequested(id());
}

void NoteWidget::showToast(const QString& text) {
    if (!m_toast)
        return;
    m_toast->showMessage(text);
    placeToast();
    m_toast->raise();
}

void NoteWidget::placeToast() {
    if (!m_toast || !m_toast->isVisible())
        return;
    const int x = qMax(6, (width() - m_toast->width()) / 2);
    const int y = qMax(6, height() - m_toast->height() - 42);
    m_toast->move(x, y);
    m_toast->raise();
}

void NoteWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto spec = ColorTheme::spec(m_task.color);
    const QRectF paper = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(QColor(spec.border), 1));
    painter.setBrush(QColor(spec.body));
    painter.drawRoundedRect(paper, 10, 10);
}

void NoteWidget::enterEvent(QEvent* event) {
    if (m_titleBar)
        m_titleBar->setHovered(true);
    QWidget::enterEvent(event);
}

void NoteWidget::leaveEvent(QEvent* event) {
    // 进入子控件时父窗口也可能收到 Leave；真实系统事件用全局光标兜底，
    // 合成事件（测试）直接按离开处理，避免顶栏闪烁或依赖鼠标当前位置。
    if (!event->spontaneous()) {
        if (m_titleBar)
            m_titleBar->setHovered(false);
    } else {
        QTimer::singleShot(0, this, [this]() {
            if (!m_titleBar)
                return;
            const QPoint local = mapFromGlobal(QCursor::pos());
            if (!rect().contains(local))
                m_titleBar->setHovered(false);
        });
    }
    QWidget::leaveEvent(event);
}

void NoteWidget::moveEvent(QMoveEvent* event) {
    QWidget::moveEvent(event);
    if (m_loading || !m_ready || m_applyingFlags)
        return;
    m_task.geometry = geometry();
    scheduleDesktopSave();
}

void NoteWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (m_grip) {
        m_grip->move(width() - m_grip->width(), height() - m_grip->height());
        m_grip->raise();
    }
    for (QWidget* child : findChildren<QWidget*>())
        child->update();
    update();
    if (isVisible())
        QApplication::sendPostedEvents(this, QEvent::UpdateRequest);
    updateScheduleElision();
    placeToast();
    if (m_loading || !m_ready || m_applyingFlags)
        return;
    m_task.geometry = geometry();
    scheduleDesktopSave();
}

void NoteWidget::closeEvent(QCloseEvent* event) {
    event->ignore();
    emit closeRequested(this);
}

void NoteWidget::changeEvent(QEvent* event) {
    if (event->type() == QEvent::ActivationChange && isActiveWindow())
        emit activated(this);
    if (event->type() == QEvent::WindowDeactivate && !m_applyingFlags) {
        flush();
        if (m_temporary) {
            m_temporary = false;
            applyWindowFlags();
        }
    }
    QWidget::changeEvent(event);
}

}  // namespace kl
