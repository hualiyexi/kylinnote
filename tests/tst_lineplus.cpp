#include "QtCompat.h"
#include <cstdio>
#include <memory>
#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QDir>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextLine>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include "app/Settings.h"
#include "app/TaskStore.h"
#include "db/Database.h"
#include "platform/SystemShadow.h"
#include "ui/AppStyle.h"
#include "ui/Markdown.h"
#include "ui/MarkdownEditor.h"
#include "ui/NoteWidget.h"
#include "ui/PopupMenu.h"
#include "ui/TaskDetailWidget.h"
#include "ui/design/ThemeManager.h"
#include "ui/design/TypeSystem.h"

using namespace kl;

namespace {
QRect globalRectOf(const QWidget* widget) {
    return widget ? QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size()) : QRect();
}

QRect visualLineGlobalRect(QTextEdit* edit, int blockNumber, int visualIndex) {
    QTextDocument* document = edit->document();
    QTextBlock block = document->findBlockByNumber(blockNumber);
    if (!block.isValid() || !block.layout()) return QRect();
    QTextLayout* layout = block.layout();
    if (layout->lineCount() <= 0) return QRect();
    const QTextLine line = layout->lineAt(qBound(0, visualIndex, layout->lineCount() - 1));
    QTextCursor cursor(document);
    cursor.setPosition(block.position() + line.textStart());
    const QRect local = edit->cursorRect(cursor);
    return QRect(edit->viewport()->mapToGlobal(local.topLeft()), local.size());
}

int visualLineCount(QTextEdit* edit, int blockNumber) {
    QTextBlock block = edit->document()->findBlockByNumber(blockNumber);
    return (block.isValid() && block.layout()) ? block.layout()->lineCount() : 0;
}

// 直接投递 Qt 悬停移动事件到 viewport（与 Qt 未开鼠标跟踪时的原生悬停路径一致）。
void hoverViewportAt(QTextEdit* edit, const QPoint& localPos) {
    QHoverEvent move(QEvent::HoverMove, QPointF(localPos), QPointF(localPos - QPoint(4, 0)), Qt::NoModifier);
    QApplication::sendEvent(edit->viewport(), &move);
}

void leaveEditorAndPlus(QTextEdit* edit, QWidget* plus) {
    QEvent leaveVp(QEvent::Leave);
    QApplication::sendEvent(edit->viewport(), &leaveVp);
    if (plus) {
        QEvent leavePlus(QEvent::Leave);
        QApplication::sendEvent(plus, &leavePlus);
    }
}

bool sendKeyTo(QObject* target, int key) {
    QKeyEvent keyEvent(QEvent::KeyPress, key, Qt::NoModifier);
    return QApplication::sendEvent(target, &keyEvent);
}

QAction* findMenuAction(QMenu* menu, const QString& name) {
    return menu ? menu->findChild<QAction*>(name) : nullptr;
}

#ifdef Q_OS_WIN
bool pointBelongsToWindow(const QPoint& globalPos, const QWidget* window) {
    if (!window) return false;
    const POINT pt = {globalPos.x(), globalPos.y()};
    const HWND hit = WindowFromPoint(pt);
    if (!hit) return false;
    return reinterpret_cast<HWND>(GetAncestor(hit, GA_ROOT)) == reinterpret_cast<HWND>(window->winId());
}
#endif
}  // namespace

class LinePlusTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        if (QApplication::platformName() != QLatin1String("windows"))
            QSKIP("行加号弹层/焦点测试要求原生 windows 平台");
        AppStyle::apply(*qobject_cast<QApplication*>(qApp));
        kl::disableNativeWindowShadows();
        ThemeManager::instance().setPreference(ThemeManager::Preference::Light);
    }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        qputenv("KYLINMEMO_DATA_DIR", m_dir->path().toUtf8());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_dir->path() + QStringLiteral("/settings"));
        ThemeManager::instance().setPreference(ThemeManager::Preference::Light);
        QString error;
        QVERIFY2(Database::instance().openAt(m_dir->path() + QStringLiteral("/lineplus.db"), &error),
                 qPrintable(error));
        m_store.reset(new TaskStore(Database::instance().connection()));
        QVERIFY(m_store->load(&error));
        m_savedCursorPos = QCursor::pos();
    }

    void cleanup() {
        QCursor::setPos(m_savedCursorPos);
        for (QWidget* w : qApp->topLevelWidgets()) {
            if (w->objectName() == QLatin1String("QtTestTempWindow")) w->close();
        }
        m_store.reset();
        Database::instance().close();
        m_dir.reset();
    }

    void hoverCursorAndSoftHardLines() {
        QWidget host;
        host.resize(420, 360);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(28, 12, 20, 12);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        auto* outsideFocus = new QLineEdit(&host);
        layout->addWidget(outsideFocus);
        const QString longLine = QStringLiteral("软换行测试段落需要足够长度以跨越多个视觉行显示，并且保持同一个源码块编号不变用于块格式操作");
        editor->setContent(QStringLiteral("短行\n%1\n- 列表项\n\n最后一行").arg(longLine + longLine));
        host.show();
        outsideFocus->setFocus();
        QTest::qWait(60);

        auto* plus = editor->linePlusButton();
        auto* textEdit = editor->textEditor();
        QVERIFY(plus && textEdit);
        // 焦点在外部输入框且未悬停正文：+ 不应常亮。
        // The editor rechecks the system cursor after a synthetic leave.
        QCursor::setPos(outsideFocus->mapToGlobal(outsideFocus->rect().center()));
        leaveEditorAndPlus(textEdit, plus);
        QTRY_VERIFY2(!plus->isVisible(), "Plus must not be always-on when neither hovered nor editor-focused");

        // 1) 硬行悬停：+ 出现在该行左侧、垂直中心对齐该视觉行、不遮文字。
        const QRect line0 = visualLineGlobalRect(textEdit, 0, 0);
        QPoint p0InVp = textEdit->viewport()->mapFromGlobal(line0.topLeft() + QPoint(4, line0.height() / 2));
        hoverViewportAt(textEdit, p0InVp);
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 0);
        const QRect plusGlobal = globalRectOf(plus);
        QVERIFY2(plusGlobal.right() < line0.left(),
                 qPrintable(QStringLiteral("plus right %1 should be left of text left %2").arg(plusGlobal.right()).arg(line0.left())));
        QVERIFY(qAbs(plusGlobal.center().y() - line0.center().y()) <= 3);

        // 2) 软换行的第二个视觉行：+ 跟随视觉行 y，block 号仍是同一源码行。
        QVERIFY(visualLineCount(textEdit, 1) >= 2);
        const QRect soft0 = visualLineGlobalRect(textEdit, 1, 0);
        const QRect soft1 = visualLineGlobalRect(textEdit, 1, 1);
        QVERIFY(soft1.top() > soft0.top());
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(soft1.topLeft() + QPoint(6, soft1.height() / 2)));
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 1);
        const QRect softPlusGlobal = globalRectOf(plus);
        QVERIFY(qAbs(softPlusGlobal.center().y() - soft1.center().y()) <= 3);
        QVERIFY2(qAbs(softPlusGlobal.center().y() - soft0.center().y()) > soft0.height() / 2,
                 "Plus must follow soft-wrapped visual line, not block first line");
        QVERIFY(softPlusGlobal.right() < soft1.left());

        // 3) 列表项、空行：均跟随对应行出现 +。
        const QRect listLine = visualLineGlobalRect(textEdit, 2, 0);
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(listLine.topLeft() + QPoint(4, listLine.height() / 2)));
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 2);

        const QRect emptyLine = visualLineGlobalRect(textEdit, 3, 0);
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(emptyLine.topLeft() + QPoint(4, emptyLine.height() / 2)));
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 3);
        QVERIFY(qAbs(globalRectOf(plus).center().y() - emptyLine.center().y()) <= 3);

        // 4) 鼠标离开正文与 + 后，回退到光标行（焦点在正文）；焦点离开正文后隐藏。
        QTextCursor cursor(textEdit->document());
        const QTextBlock block4 = textEdit->document()->findBlockByNumber(4);
        cursor.setPosition(block4.position() + 2);
        textEdit->setFocus();
        textEdit->setTextCursor(cursor);
        leaveEditorAndPlus(textEdit, plus);
        QTRY_COMPARE(editor->linePlusBlockNumber(), 4);
        QTRY_VERIFY(plus->isVisible());
        const QRect line4 = visualLineGlobalRect(textEdit, 4, 0);
        QVERIFY(qAbs(globalRectOf(plus).center().y() - line4.center().y()) <= 4);

        outsideFocus->setFocus();
        QTRY_VERIFY(outsideFocus->hasFocus());
        leaveEditorAndPlus(textEdit, plus);
        QTRY_VERIFY(!plus->isVisible());
    }

    void emptyFirstLinePlusAndH3Undo() {
        QWidget host;
        host.resize(320, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QString());
        host.show();
        editor->textEditor()->setFocus();
        QTextCursor c(editor->textEditor()->document());
        c.movePosition(QTextCursor::Start);
        editor->textEditor()->setTextCursor(c);
        QTest::qWait(40);

        auto* plus = editor->linePlusButton();
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 0);

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        // 打开菜单（通过 + 的 click 语义）零写入。
        plus->click();
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        QVERIFY(qobject_cast<PopupMenu*>(editor->lineMenu()) != nullptr);
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), QString());
        editor->lineMenu()->hide();
        QTest::qWait(30);
        QCOMPARE(contentSpy.count(), 0);

        // 空首行套 H3 -> "### "，单次撤销恢复空串。
        QVERIFY(editor->openLineMenu(0));
        QTest::qWait(20);
        QAction* h3 = findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuH3"));
        QVERIFY(h3);
        h3->trigger();
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QCOMPARE(editor->content(), QStringLiteral("### "));
        editor->textEditor()->undo();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QString());
    }

    void menuPinnedOpenAndCancelZeroWrites() {
        QWidget host;
        host.resize(380, 340);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(26, 12, 20, 12);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        auto* outsideFocus = new QLineEdit(&host);
        layout->addWidget(outsideFocus);
        editor->setContent(QStringLiteral("第0行\n第1行\n第2行\n第3行"));
        host.show();
        outsideFocus->setFocus();
        outsideFocus->setText(QStringLiteral("标题草稿"));
        QTest::qWait(30);

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        const QString before = editor->content();
        const bool undoBefore = editor->textEditor()->document()->isUndoAvailable();
        const QTextCursor cursorBefore = editor->textEditor()->textCursor();

        // 悬停第 2 行让 + 出现在第 2 行，点击 + 打开钉住第 2 行的菜单。
        auto* textEdit = editor->textEditor();
        const QRect line2 = visualLineGlobalRect(textEdit, 2, 0);
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(line2.topLeft() + QPoint(4, line2.height() / 2)));
        QTRY_VERIFY(editor->linePlusButton()->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 2);
        editor->linePlusButton()->click();
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        const QPoint menuPosPinned = editor->lineMenu()->pos();
        const QPoint plusPosPinned = editor->linePlusButton()->pos();
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), before);
        QCOMPARE(textEdit->document()->isUndoAvailable(), undoBefore);

        // 菜单打开期间悬停别的行：菜单与 + 都钉在点击的第 2 行。
        const QRect line0 = visualLineGlobalRect(textEdit, 0, 0);
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(line0.topLeft() + QPoint(4, line0.height() / 2)));
        QTest::qWait(60);
        QCOMPARE(editor->lineMenu()->pos(), menuPosPinned);
        QCOMPARE(editor->linePlusButton()->pos(), plusPosPinned);
        QCOMPARE(editor->linePlusBlockNumber(), 2);
        // 打开期间按方向键不能移动编辑器光标。
        sendKeyTo(textEdit, Qt::Key_Down);
        QCOMPARE(textEdit->textCursor(), cursorBefore);

        // Esc 取消：零写入、菜单关闭。
        sendKeyTo(textEdit, Qt::Key_Escape);
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QTest::qWait(40);
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), before);
        QCOMPARE(textEdit->document()->isUndoAvailable(), undoBefore);
        QCOMPARE(textEdit->textCursor(), cursorBefore);
        QCOMPARE(outsideFocus->text(), QStringLiteral("标题草稿"));
        QVERIFY(outsideFocus->hasFocus());
    }

    void menuCancelKeepsFocusAndOutsideClickZeroWrites() {
        QWidget host;
        host.resize(380, 340);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(26, 12, 20, 12);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        auto* outsideFocus = new QLineEdit(&host);
        layout->addWidget(outsideFocus);
        editor->setContent(QStringLiteral("第0行\n第1行\n第2行\n第3行"));
        host.show();
        outsideFocus->setFocus();
        outsideFocus->setText(QStringLiteral("标题草稿"));
        QTest::qWait(30);

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        const QString before = editor->content();
        const bool undoBefore = editor->textEditor()->document()->isUndoAvailable();

        QVERIFY(editor->openLineMenu(2));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        sendKeyTo(editor->textEditor(), Qt::Key_Escape);
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QTest::qWait(40);
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), before);
        QCOMPARE(editor->textEditor()->document()->isUndoAvailable(), undoBefore);
        QVERIFY(outsideFocus->hasFocus());
        QCOMPARE(outsideFocus->text(), QStringLiteral("标题草稿"));

        // 再次打开后模拟菜单外鼠标按下取消：零写入。
        QVERIFY(editor->openLineMenu(2));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        const QRect menuGlobalRect = globalRectOf(editor->lineMenu());
        QPoint outsideGlobal(menuGlobalRect.left() - 60, menuGlobalRect.top() - 30);
        QVERIFY(!menuGlobalRect.contains(outsideGlobal));
        QMouseEvent outsidePress(QEvent::MouseButtonPress, QPoint(5, 5), outsideGlobal,
                                 Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(outsideFocus, &outsidePress);
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QTest::qWait(30);
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), before);
    }

    void menuItemRealMouseClickAppliesWithSingleUndo() {
        QWidget host;
        host.resize(380, 300);
        host.setWindowFlags(host.windowFlags() | Qt::WindowStaysOnTopHint);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(26, 12, 20, 12);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("零行\n一行\n## 二行\n三行"));
        host.show();
        host.raise();
        host.activateWindow();
        QTest::qWait(60);
        auto* edit = editor->textEditor();
        edit->setFocus();
        QTextCursor cursor(edit->document());
        cursor.setPosition(edit->document()->findBlockByNumber(0).position());
        edit->setTextCursor(cursor);
        QTest::qWait(30);

        QVERIFY(editor->openLineMenu(2));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        auto* menu = editor->lineMenu();
        QAction* h1 = findMenuAction(menu, QStringLiteral("lineMenuH1"));
        QVERIFY(h1);
        const QPoint itemGlobal = menu->mapToGlobal(menu->actionGeometry(h1).center());
#ifdef Q_OS_WIN
        if (pointBelongsToWindow(itemGlobal, menu)) {
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(h1).center());
        } else {
            // 若桌面有置顶外部窗口覆盖菜单位置，退回直接投递鼠标事件验证 QMenu 触发链。
            QMouseEvent press(QEvent::MouseButtonPress, menu->actionGeometry(h1).center(), itemGlobal,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(menu, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, menu->actionGeometry(h1).center(), itemGlobal,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(menu, &release);
        }
#endif
        QTest::qWait(60);
        QTRY_VERIFY(!menu->isVisible());
        QCOMPARE(editor->content(), QStringLiteral("零行\n一行\n# 二行\n三行"));
        QCOMPARE(edit->textCursor().blockNumber(), 2);
        edit->undo();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("零行\n一行\n## 二行\n三行"));
    }

    void paragraphConversionsAndIdempotenceAndDivider() {
        QWidget host;
        host.resize(360, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        editor->setContent(QStringLiteral("## 旧标题"));
        const struct { const char* item; const char* expected; const char* htmlToken; } steps[] = {
            {"lineMenuH1", "# 旧标题", "<h1"},
            {"lineMenuH2", "## 旧标题", "<h2"},
            {"lineMenuH3", "### 旧标题", "<h3"},
            {"lineMenuOrderedList", "1. 旧标题", "<ol"},
            {"lineMenuUnorderedList", "- 旧标题", "<ul"},
            {"lineMenuChecklist", "- [ ] 旧标题", "<ul"},
            {"lineMenuQuote", "> 旧标题", "<blockquote"},
            {"lineMenuParagraph", "旧标题", "<p"},
        };
        for (const auto& step : steps) {
            QVERIFY(editor->openLineMenu(0));
            QTRY_VERIFY(editor->lineMenu()->isVisible());
            QAction* action = findMenuAction(editor->lineMenu(), QString::fromLatin1(step.item));
            QVERIFY(action);
            action->trigger();
            QTRY_VERIFY(!editor->lineMenu()->isVisible());
            QCOMPARE(editor->content(), QString::fromUtf8(step.expected));
            QVERIFY(editor->preview()->document()->toPlainText().contains(QStringLiteral("旧标题")));
            QVERIFY(Markdown::toHtml(editor->content()).contains(QString::fromLatin1(step.htmlToken)));
        }
        editor->applyFormat(MarkdownEditor::FormatAction::Heading1);
        QCOMPARE(editor->content(), QStringLiteral("# 旧标题"));

        // 幂等：已是 H1 再点 H1 不产生写入信号。
        editor->setContent(QStringLiteral("# 已是标题"));
        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        QVERIFY(editor->openLineMenu(0));
        findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuH1"))->trigger();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("# 已是标题"));
        QCOMPARE(contentSpy.count(), 0);

        // 分隔线：空行就地替换为 ___（解析为 <hr> 而非 Setext 标题），单次撤销恢复空行。
        editor->setContent(QStringLiteral("上段\n\n下段"));
        QVERIFY(editor->openLineMenu(1));
        findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuDivider"))->trigger();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("上段\n___\n下段"));
        QVERIFY(Markdown::toHtml(editor->content()).contains(QStringLiteral("<hr")));
        editor->textEditor()->undo();
        QTest::qWait(30);
        QCOMPARE(editor->content(), QStringLiteral("上段\n\n下段"));

        // 非空行在其下方插入分隔线，原文完整保留且渲染 <hr>。
        QVERIFY(editor->openLineMenu(0));
        findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuDivider"))->trigger();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("上段\n___\n\n下段"));
        QVERIFY(Markdown::toHtml(editor->content()).contains(QStringLiteral("<hr")));
        editor->textEditor()->undo();
        QTest::qWait(30);
        QCOMPARE(editor->content(), QStringLiteral("上段\n\n下段"));
    }

    void hostCapabilitiesGateAttachmentSubtaskTag() {
        QWidget host;
        host.resize(360, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("正文"));
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        QVERIFY(editor->openLineMenu(0));
        QMenu* menu = editor->lineMenu();
        const QStringList required = {
            QStringLiteral("lineMenuParagraph"), QStringLiteral("lineMenuH1"), QStringLiteral("lineMenuH2"),
            QStringLiteral("lineMenuH3"), QStringLiteral("lineMenuOrderedList"), QStringLiteral("lineMenuUnorderedList"),
            QStringLiteral("lineMenuChecklist"), QStringLiteral("lineMenuQuote"), QStringLiteral("lineMenuDivider")};
        for (const QString& name : required) {
            QAction* action = findMenuAction(menu, name);
            QVERIFY2(action && action->isEnabled(), qPrintable(name));
        }
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuAttachment")));
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuSubtask")));
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuTag")));
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuHostSeparator")));
        menu->hide();
        QTest::qWait(20);

        int attachCount = 0, subtaskCount = 0, tagCount = 0;
        connect(editor, &MarkdownEditor::attachmentRequested, this, [&]() { ++attachCount; });
        QVERIFY(editor->openLineMenu(0));
        QVERIFY(findMenuAction(menu, QStringLiteral("lineMenuAttachment")));
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuSubtask")));
        QVERIFY(!findMenuAction(menu, QStringLiteral("lineMenuTag")));
        findMenuAction(menu, QStringLiteral("lineMenuAttachment"))->trigger();
        QTest::qWait(30);
        QCOMPARE(attachCount, 1);
        QCOMPARE(editor->content(), QStringLiteral("正文"));

        connect(editor, &MarkdownEditor::subtaskRequested, this, [&]() { ++subtaskCount; });
        connect(editor, &MarkdownEditor::tagRequested, this, [&]() { ++tagCount; });
        QVERIFY(editor->openLineMenu(0));
        QVERIFY(findMenuAction(menu, QStringLiteral("lineMenuHostSeparator")));
        findMenuAction(menu, QStringLiteral("lineMenuSubtask"))->trigger();
        QTest::qWait(20);
        QCOMPARE(subtaskCount, 1);
        QVERIFY(editor->openLineMenu(0));
        findMenuAction(menu, QStringLiteral("lineMenuTag"))->trigger();
        QTest::qWait(20);
        QCOMPARE(tagCount, 1);
        QCOMPARE(editor->content(), QStringLiteral("正文"));

        // 真实 NoteWidget 已连接 attachmentRequested：附件自动出现；开关菜单不触发 saveRequested。
        const QString id = m_store->createTask(QStringLiteral("便签宿主"));
        NoteWidget note(m_store->entity(id));
        note.setStore(m_store.get());
        note.show();
        QTest::qWait(80);
        QSignalSpy noteSaveSpy(&note, &NoteWidget::saveRequested);
        auto* noteEditor = note.findChild<MarkdownEditor*>();
        QVERIFY(noteEditor);
        noteEditor->textEditor()->setFocus();
        QVERIFY(noteEditor->openLineMenu(0));
        QTRY_VERIFY(noteEditor->lineMenu()->isVisible());
        QVERIFY(findMenuAction(noteEditor->lineMenu(), QStringLiteral("lineMenuAttachment")));
        noteEditor->lineMenu()->hide();
        QTest::qWait(60);
        QCOMPARE(noteSaveSpy.count(), 0);
        QVERIFY(!note.descriptionDirty());
        note.close();
    }

    void compactBodyFontAppliesWithoutChangingContent() {
        QWidget host;
        host.resize(360, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        const QString src = QStringLiteral("第一行正文\n**加粗**正文\n第三行");
        editor->setContent(src);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        auto blockFontSize = [](QTextEdit* edit, int bn) {
            QTextBlock b = edit->document()->findBlockByNumber(bn);
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (f.isValid() && !f.text().trimmed().isEmpty())
                    return f.charFormat().fontPointSize();
            }
            return b.charFormat().fontPointSize();
        };

        const qreal normalPt = ds::pointSize(ds::TypeScale::Body);
        const qreal compactPt = ds::pointSize(ds::TypeScale::Menu);
        QCOMPARE(compactPt, 9.75);
        QVERIFY(qAbs(blockFontSize(editor->textEditor(), 0) - normalPt) < 0.05);

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        const bool undoBefore = editor->textEditor()->document()->isUndoAvailable();
        const bool modifiedBefore = editor->textEditor()->document()->isModified();
        editor->setCompact(true);
        QVERIFY(editor->isCompact());
        QCOMPARE(editor->textEditor()->document()->blockCount(), 3);
        for (int bn = 0; bn < 3; ++bn)
            QVERIFY2(qAbs(blockFontSize(editor->textEditor(), bn) - compactPt) < 0.05,
                     qPrintable(QStringLiteral("block %1 font=%2 expected=%3")
                                    .arg(bn).arg(blockFontSize(editor->textEditor(), bn)).arg(compactPt)));
        QCOMPARE(editor->content(), src);
        QCOMPARE(editor->textEditor()->document()->isUndoAvailable(), undoBefore);
        QCOMPARE(editor->textEditor()->document()->isModified(), modifiedBefore);
        QTest::qWait(50);
        QCOMPARE(contentSpy.count(), 0);

        editor->setCompact(false);
        QVERIFY(!editor->isCompact());
        QVERIFY(qAbs(blockFontSize(editor->textEditor(), 0) - normalPt) < 0.05);
        QCOMPARE(editor->content(), src);
        QCOMPARE(contentSpy.count(), 0);

        // 旧详情（TaskDetailWidget，不调 setCompact）仍保持 Body 字号。
        const QString id = m_store->createTask(QStringLiteral("非紧凑字号"));
        Entity task = m_store->entity(id);
        task.body = QStringLiteral("详情正文");
        QVERIFY(m_store->saveTask(task));
        TaskDetailWidget detail(m_store.get());
        QVERIFY(detail.setTask(id));
        auto* detailEditor = detail.findChild<MarkdownEditor*>();
        QVERIFY(detailEditor);
        QVERIFY(!detailEditor->isCompact());
        QVERIFY(qAbs(blockFontSize(detailEditor->textEditor(), 0) - normalPt) < 0.05);
        detail.close();
    }

    void readOnlyDisabledPreviewAndToggleSuppress() {
        QWidget host;
        host.resize(360, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("第一行\n第二行"));
        host.show();
        host.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        editor->textEditor()->setFocus();
        QTest::qWait(30);

        auto* plus = editor->linePlusButton();
        QTRY_VERIFY(plus->isVisible());
        editor->textEditor()->setReadOnly(true);
        QTRY_VERIFY(!plus->isVisible());
        QVERIFY(!editor->openLineMenu(0));
        editor->applyFormat(MarkdownEditor::FormatAction::Heading1);
        QCOMPARE(editor->content(), QStringLiteral("第一行\n第二行"));

        editor->textEditor()->setReadOnly(false);
        QTRY_VERIFY(plus->isVisible());
        editor->textEditor()->setEnabled(false);
        QVERIFY(!editor->openLineMenu(0));
        QTRY_VERIFY(!plus->isVisible());
        editor->textEditor()->setEnabled(true);
        editor->textEditor()->setFocus();
        QTRY_VERIFY(plus->isVisible());

        editor->setPreview(true);
        QTest::qWait(30);
        QVERIFY(!editor->openLineMenu(0));
        QTRY_VERIFY(!plus->isVisible());
        editor->setPreview(false);
        QTRY_VERIFY(plus->isVisible());

        editor->setLinePlusEnabled(false);
        QVERIFY(!editor->linePlusEnabled());
        QVERIFY(!editor->openLineMenu(0));
        QVERIFY(!plus->isVisible());
        QCOMPARE(editor->layout()->contentsMargins().left(), 0);
        editor->setLinePlusEnabled(true);
        QVERIFY(editor->linePlusEnabled());
        QTRY_VERIFY(plus->isVisible());
    }

    void flowLayoutOuterScrollTracksVisibleLines() {
        const QString id = m_store->createTask(QStringLiteral("FlowLayout滚动"));
        Entity task = m_store->entity(id);
        QStringList sourceLines;
        for (int i = 0; i < 40; ++i)
            sourceLines.append(QStringLiteral("第 %1 行内容保持足够长度以便滚动定位").arg(i));
        for (int i = 0; i < 30; ++i) sourceLines.append(QString());
        sourceLines.append(QStringLiteral("尾部行"));
        task.body = sourceLines.join(QLatin1Char('\n'));
        QVERIFY(m_store->saveTask(task));

        TaskDetailWidget detail(m_store.get());
        detail.resize(460, 420);
        QVERIFY(detail.setTask(id));
        detail.show();
        QTest::qWait(100);

        auto* scroll = detail.findChild<QScrollArea*>(QStringLiteral("DetailScroll"));
        auto* editor = detail.findChild<MarkdownEditor*>();
        QVERIFY(scroll && editor);
        QVERIFY(editor->flowLayout());
        auto* plus = editor->linePlusButton();
        auto* textEdit = editor->textEditor();

        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum() / 2);
        QApplication::processEvents();
        QTest::qWait(60);
        const QRect vpGlobal = globalRectOf(scroll->viewport());
        int targetBlock = -1;
        for (int bn = 0; bn < textEdit->document()->blockCount(); ++bn) {
            const QRect r = visualLineGlobalRect(textEdit, bn, 0);
            if (r.top() > vpGlobal.top() + 30 && r.bottom() < vpGlobal.bottom() - 80) {
                targetBlock = bn;
                break;
            }
        }
        QVERIFY(targetBlock > 0);
        const QRect targetLine = visualLineGlobalRect(textEdit, targetBlock, 0);
        hoverViewportAt(textEdit, textEdit->viewport()->mapFromGlobal(targetLine.topLeft() + QPoint(8, targetLine.height() / 2)));
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), targetBlock);
        QVERIFY(vpGlobal.contains(globalRectOf(plus).center()));
        QVERIFY(globalRectOf(plus).right() < targetLine.left());

        QVERIFY(editor->openLineMenu(targetBlock));
        findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuChecklist"))->trigger();
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QTest::qWait(60);
        const QStringList afterLines = editor->content().split(QLatin1Char('\n'));
        QCOMPARE(afterLines.size(), sourceLines.size());
        for (int i = 0; i < afterLines.size(); ++i) {
            if (i == targetBlock) QCOMPARE(afterLines.at(i), QStringLiteral("- [ ] ") + sourceLines.at(i));
            else QCOMPARE(afterLines.at(i), sourceLines.at(i));
        }

        // 把该行滚出外层 QScrollArea 视口后，钉住菜单若仍开或 + 若在都必须与可见区域一致。
        if (editor->lineMenu()->isVisible()) editor->lineMenu()->hide();
        scroll->verticalScrollBar()->setValue(0);
        QApplication::processEvents();
        leaveEditorAndPlus(textEdit, plus);
        QTest::qWait(60);
        if (targetBlock > 3) {
            // 若 + 因光标回退仍显示，其位置也必须落在可见视口内且对应真实可见行。
            if (plus->isVisible())
                QVERIFY(vpGlobal.adjusted(0, -4, 0, 4).contains(globalRectOf(plus).center()));
        }
        detail.close();
    }

    void innerEditorScrollTracksVisibleLines() {
        QWidget host;
        host.resize(360, 220);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->textEditor()->setMinimumHeight(0);
        editor->setFixedHeight(170);
        QStringList body;
        for (int i = 0; i < 30; ++i) body.append(QStringLiteral("行%1").arg(i));
        editor->setContent(body.join(QLatin1Char('\n')));
        host.show();
        host.raise();
        host.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QTest::qWait(60);
        editor->textEditor()->verticalScrollBar()->setValue(220);
        QTest::qWait(50);

        const QRect vpGlobal = globalRectOf(editor->textEditor()->viewport());
        int targetBlock = -1;
        for (int bn = 0; bn < editor->textEditor()->document()->blockCount(); ++bn) {
            const QRect r = visualLineGlobalRect(editor->textEditor(), bn, 0);
            if (r.top() > vpGlobal.top() + 20 && r.bottom() < vpGlobal.bottom() - 20) {
                targetBlock = bn;
                break;
            }
        }
        QVERIFY(targetBlock > 0);
        const QRect r = visualLineGlobalRect(editor->textEditor(), targetBlock, 0);
        hoverViewportAt(editor->textEditor(), editor->textEditor()->viewport()->mapFromGlobal(r.topLeft() + QPoint(4, r.height() / 2)));
        auto* plus = editor->linePlusButton();
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), targetBlock);
        QVERIFY(globalRectOf(plus).top() >= vpGlobal.top() - 4);
        QVERIFY(globalRectOf(plus).bottom() <= vpGlobal.bottom() + 4);

        QVERIFY(editor->openLineMenu(targetBlock));
        findMenuAction(editor->lineMenu(), QStringLiteral("lineMenuUnorderedList"))->trigger();
        QTest::qWait(50);
        QCOMPARE(editor->content().split(QLatin1Char('\n')).at(targetBlock), QStringLiteral("- 行%1").arg(targetBlock));
    }

    void keyboardNavigationAndUndoBoundaries() {
        QWidget host;
        host.resize(360, 280);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("甲\n乙\n丙"));
        host.show();
        host.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        auto* edit = editor->textEditor();
        edit->setFocus();
        QTextCursor c(edit->document());
        c.setPosition(edit->document()->findBlockByNumber(1).position() + 1);
        edit->setTextCursor(c);
        QTest::qWait(40);
        const QTextCursor cursorBefore = edit->textCursor();

        QVERIFY(editor->openLineMenu(1));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        auto* menu = editor->lineMenu();
        QCOMPARE(menu->activeAction(), findMenuAction(menu, QStringLiteral("lineMenuParagraph")));

        sendKeyTo(edit, Qt::Key_Down);
        QCOMPARE(menu->activeAction(), findMenuAction(menu, QStringLiteral("lineMenuH1")));
        sendKeyTo(edit, Qt::Key_Down);
        QCOMPARE(menu->activeAction(), findMenuAction(menu, QStringLiteral("lineMenuH2")));
        QCOMPARE(edit->textCursor(), cursorBefore);
        QCOMPARE(editor->content(), QStringLiteral("甲\n乙\n丙"));

        sendKeyTo(edit, Qt::Key_Return);
        QTRY_VERIFY(!menu->isVisible());
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("甲\n## 乙\n丙"));
        edit->undo();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("甲\n乙\n丙"));

        // 再做一次 H1，随后开菜单 Esc 取消；Esc 不得新增撤销步（一次 undo 直接回到无格式状态）。
        QVERIFY(editor->openLineMenu(1));
        findMenuAction(menu, QStringLiteral("lineMenuH1"))->trigger();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("甲\n# 乙\n丙"));
        QVERIFY(editor->openLineMenu(1));
        QTRY_VERIFY(menu->isVisible());
        sendKeyTo(edit, Qt::Key_Escape);
        QTRY_VERIFY(!menu->isVisible());
        QTest::qWait(30);
        edit->undo();
        QTest::qWait(30);
        QCOMPARE(editor->content(), QStringLiteral("甲\n乙\n丙"));
    }

    void chineseImeCompositionSurvivesOpenAndCancel() {
        QWidget host;
        host.resize(360, 240);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 8, 16, 8);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("前缀"));
        host.show();
        host.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        auto* edit = editor->textEditor();
        edit->setFocus();
        QTextCursor c(edit->document());
        c.movePosition(QTextCursor::End);
        edit->setTextCursor(c);
        QTest::qWait(30);

        QInputMethodEvent preedit(QStringLiteral("zhongwen"), QList<QInputMethodEvent::Attribute>());
        QApplication::sendEvent(edit, &preedit);
        QApplication::processEvents();
        QTextBlock block0 = edit->document()->findBlockByNumber(0);
        QVERIFY(block0.isValid() && block0.layout());
        const QString activePreedit = QStringLiteral("zhongwen");
        QCOMPARE(block0.layout()->preeditAreaText(), activePreedit);
        const QString markdownBefore = editor->content();

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        const QRect r0 = visualLineGlobalRect(edit, 0, 0);
        hoverViewportAt(edit, edit->viewport()->mapFromGlobal(r0.topLeft() + QPoint(4, r0.height() / 2)));
        QTRY_VERIFY(editor->linePlusButton()->isVisible());
        QVERIFY(editor->openLineMenu(0));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        QCOMPARE(edit->document()->findBlockByNumber(0).layout()->preeditAreaText(), activePreedit);
        QCOMPARE(editor->content(), markdownBefore);

        sendKeyTo(edit, Qt::Key_Escape);
        QTRY_VERIFY(!editor->lineMenu()->isVisible());
        QTest::qWait(40);
        QCOMPARE(edit->document()->findBlockByNumber(0).layout()->preeditAreaText(), activePreedit);
        QCOMPARE(editor->content(), markdownBefore);
        QCOMPARE(contentSpy.count(), 0);

        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("中文"));
        QApplication::sendEvent(edit, &commit);
        QTest::qWait(40);
        QVERIFY(editor->content().contains(QStringLiteral("中文")));
        QCOMPARE(edit->document()->findBlockByNumber(0).layout()->preeditAreaText(), QString());
    }

#ifdef Q_OS_WIN
    void nativePointerRealClickOnTopmostWindow() {
        QWidget host;
        host.resize(420, 260);
        const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
        host.move(avail.right() - host.width() - 120, avail.top() + 80);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(28, 14, 20, 14);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("原生点击第0行\n原生点击第1行\n原生点击第2行"));
        host.show();
        QTest::qWait(60);

        const QRect r1 = visualLineGlobalRect(editor->textEditor(), 1, 0);
        const QPoint vpPos = editor->textEditor()->viewport()->mapFromGlobal(r1.topLeft() + QPoint(6, r1.height() / 2));
        hoverViewportAt(editor->textEditor(), vpPos);
        auto* plus = editor->linePlusButton();
        QTRY_VERIFY(plus->isVisible());
        QCOMPARE(editor->linePlusBlockNumber(), 1);
        QVERIFY(globalRectOf(plus).right() < r1.left());

        QSignalSpy contentSpy(editor, &MarkdownEditor::contentChanged);
        const QPoint plusLocal = plus->rect().center();
        QMouseEvent pressOnPlus(QEvent::MouseButtonPress, plusLocal, plus->mapToGlobal(plusLocal),
                                Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::postEvent(plus, new QMouseEvent(pressOnPlus));
        QApplication::processEvents();
        QMouseEvent releaseOnPlus(QEvent::MouseButtonRelease, plusLocal, plus->mapToGlobal(plusLocal),
                                  Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::postEvent(plus, new QMouseEvent(releaseOnPlus));
        QTRY_VERIFY(editor->lineMenu()->isVisible());
        auto* menu = editor->lineMenu();
        QCOMPARE(menu->actions().size(), 9);
        QCOMPARE(contentSpy.count(), 0);
        QCOMPARE(editor->content(), QStringLiteral("原生点击第0行\n原生点击第1行\n原生点击第2行"));

        QAction* h2 = findMenuAction(menu, QStringLiteral("lineMenuH2"));
        QVERIFY(h2);
        const QPoint itemPos = menu->actionGeometry(h2).center();
        QMouseEvent menuPress(QEvent::MouseButtonPress, itemPos, menu->mapToGlobal(itemPos),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::postEvent(menu, new QMouseEvent(menuPress));
        QApplication::processEvents();
        QMouseEvent menuRelease(QEvent::MouseButtonRelease, itemPos, menu->mapToGlobal(itemPos),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::postEvent(menu, new QMouseEvent(menuRelease));
        QTRY_VERIFY(!menu->isVisible());
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("原生点击第0行\n## 原生点击第1行\n原生点击第2行"));
        QCOMPARE(editor->textEditor()->textCursor().blockNumber(), 1);
        editor->textEditor()->undo();
        QTest::qWait(40);
        QCOMPARE(editor->content(), QStringLiteral("原生点击第0行\n原生点击第1行\n原生点击第2行"));
    }
#endif

    void lightAndDarkThemePopupVisualProbe() {
        const QString outDir = kl::envString("LINEPLUS_SHOT_DIR");
        if (outDir.isEmpty()) return;
        QDir().mkpath(outDir);

        QWidget host;
        host.setWindowFlags(host.windowFlags() | Qt::WindowStaysOnTopHint);
        host.resize(420, 320);
        const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
        host.move(avail.left() + 60, avail.top() + 60);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(24, 12, 20, 12);
        auto* editor = new MarkdownEditor(&host);
        layout->addWidget(editor);
        editor->setContent(QStringLiteral("第一行普通正文\n- 列表示例\n检查文字\n\n最后一行"));
        host.show();
        host.raise();
        host.activateWindow();
        QTest::qWait(60);

        for (int pass = 0; pass < 2; ++pass) {
            ThemeManager::instance().setPreference(pass == 0 ? ThemeManager::Preference::Light
                                                             : ThemeManager::Preference::Dark);
            QTest::qWait(50);
            const QString suffix = pass == 0 ? QStringLiteral("light") : QStringLiteral("dark");
            const QRect r2 = visualLineGlobalRect(editor->textEditor(), 2, 0);
            hoverViewportAt(editor->textEditor(), editor->textEditor()->viewport()->mapFromGlobal(r2.topLeft() + QPoint(6, r2.height() / 2)));
            QTRY_VERIFY(editor->linePlusButton()->isVisible());
            QCOMPARE(editor->linePlusBlockNumber(), 2);
            QVERIFY(editor->openLineMenu(2));
            QTRY_VERIFY(editor->lineMenu()->isVisible());
            QTest::qWait(50);

            auto* menu = editor->lineMenu();
            const QRect plusGlobal = globalRectOf(editor->linePlusButton());
            const int margin = PopupMenu::shadowMargin();
            const QRect cardGlobal(menu->mapToGlobal(QPoint(margin, margin)),
                                   menu->size() - QSize(2 * margin, 2 * margin));
            const QRect unionRect = cardGlobal.united(plusGlobal.adjusted(-10, -10, 10, 10)).adjusted(-32, -32, 32, 32);
            const QRect hostGlobal = globalRectOf(&host);

            for (int bg = 0; bg < 2; ++bg) {
                // 分别合成到浅色与深色背景，检查透明边距阴影与卡片边界。
                QImage composite(unionRect.size(), QImage::Format_ARGB32_Premultiplied);
                composite.fill(bg == 0 ? QColor(QStringLiteral("#EEF1F6")) : QColor(QStringLiteral("#20242B")));
                QPainter painter(&composite);
                painter.drawPixmap(hostGlobal.topLeft() - unionRect.topLeft(), host.grab());
                painter.drawPixmap(globalRectOf(menu).topLeft() - unionRect.topLeft(), menu->grab());
                painter.end();
                composite.save(outDir + QStringLiteral("/line-menu-") + suffix
                               + (bg == 0 ? QStringLiteral("-onlight.png") : QStringLiteral("-ondark.png")));
            }
            menu->hide();
            QTest::qWait(30);
        }
        ThemeManager::instance().setPreference(ThemeManager::Preference::Light);
    }

private:
    QPoint m_savedCursorPos;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<TaskStore> m_store;
};

QTEST_MAIN(LinePlusTest)
#include "tst_lineplus.moc"
