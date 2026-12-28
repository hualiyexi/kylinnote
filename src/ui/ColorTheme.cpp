#include "UiCompat.h"
#include "ColorTheme.h"

#include "design/DesignTokens.h"
#include "design/ThemeManager.h"

#include <QByteArray>
#include <QColor>
#include <QPalette>
#include <QWidget>

namespace kl {
namespace {

struct NoteRoles {
    ds::ColorToken body;
    ds::ColorToken border;
    ds::ColorToken text;
    ds::ColorToken muted;
    ds::ColorToken selection;
};

NoteRoles rolesFor(NoteColor c) {
    switch (c) {
        case NoteColor::Blue:
            return {ds::ColorToken::NoteBlue, ds::ColorToken::NoteBlueBorder,
                    ds::ColorToken::NoteBlueText, ds::ColorToken::NoteBlueMuted,
                    ds::ColorToken::NoteBlueSelection};
        case NoteColor::Green:
            return {ds::ColorToken::NoteGreen, ds::ColorToken::NoteGreenBorder,
                    ds::ColorToken::NoteGreenText, ds::ColorToken::NoteGreenMuted,
                    ds::ColorToken::NoteGreenSelection};
        case NoteColor::Pink:
            return {ds::ColorToken::NotePink, ds::ColorToken::NotePinkBorder,
                    ds::ColorToken::NotePinkText, ds::ColorToken::NotePinkMuted,
                    ds::ColorToken::NotePinkSelection};
        case NoteColor::Purple:
            return {ds::ColorToken::NotePurple, ds::ColorToken::NotePurpleBorder,
                    ds::ColorToken::NotePurpleText, ds::ColorToken::NotePurpleMuted,
                    ds::ColorToken::NotePurpleSelection};
        case NoteColor::White:
            return {ds::ColorToken::NoteWhite, ds::ColorToken::NoteWhiteBorder,
                    ds::ColorToken::NoteWhiteText, ds::ColorToken::NoteWhiteMuted,
                    ds::ColorToken::NoteWhiteSelection};
        case NoteColor::Peach:
            return {ds::ColorToken::NotePeach, ds::ColorToken::NotePeachBorder,
                    ds::ColorToken::NotePeachText, ds::ColorToken::NotePeachMuted,
                    ds::ColorToken::NotePeachSelection};
        case NoteColor::Periwinkle:
            return {ds::ColorToken::NotePeriwinkle, ds::ColorToken::NotePeriwinkleBorder,
                    ds::ColorToken::NotePeriwinkleText, ds::ColorToken::NotePeriwinkleMuted,
                    ds::ColorToken::NotePeriwinkleSelection};
        case NoteColor::LightGray:
            return {ds::ColorToken::NoteLightGray, ds::ColorToken::NoteLightGrayBorder,
                    ds::ColorToken::NoteLightGrayText, ds::ColorToken::NoteLightGrayMuted,
                    ds::ColorToken::NoteLightGraySelection};
        case NoteColor::DarkGray:
            return {ds::ColorToken::NoteDarkGray, ds::ColorToken::NoteDarkGrayBorder,
                    ds::ColorToken::NoteDarkGrayText, ds::ColorToken::NoteDarkGrayMuted,
                    ds::ColorToken::NoteDarkGraySelection};
        case NoteColor::Navy:
            return {ds::ColorToken::NoteNavy, ds::ColorToken::NoteNavyBorder,
                    ds::ColorToken::NoteNavyText, ds::ColorToken::NoteNavyMuted,
                    ds::ColorToken::NoteNavySelection};
        case NoteColor::Black:
            return {ds::ColorToken::NoteBlack, ds::ColorToken::NoteBlackBorder,
                    ds::ColorToken::NoteBlackText, ds::ColorToken::NoteBlackMuted,
                    ds::ColorToken::NoteBlackSelection};
        case NoteColor::Yellow:
        default:
            return {ds::ColorToken::NoteYellow, ds::ColorToken::NoteYellowBorder,
                    ds::ColorToken::NoteYellowText, ds::ColorToken::NoteYellowMuted,
                    ds::ColorToken::NoteYellowSelection};
    }
}

const char *tokenHex(ds::ColorToken token) {
    static QByteArray storage[static_cast<int>(ds::ColorToken::Count)];
    QByteArray &slot = storage[static_cast<int>(token)];
    if (slot.isEmpty())
        slot = ds::color(token, ds::Theme::Light).name(QColor::HexRgb).toUpper().toLatin1();
    return slot.constData();
}

QString rgbaCss(ds::ColorToken token, int alpha) {
    const QColor color = ds::color(token, ds::Theme::Light);
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red()).arg(color.green()).arg(color.blue()).arg(alpha);
}

void applyTemplate(QString *text, const char *key, const QString &value) {
    text->replace(QLatin1String(key), value);
}

} // namespace

ColorTheme::Spec ColorTheme::spec(NoteColor c) {
    const NoteRoles roles = rolesFor(c);
    const char *body = tokenHex(roles.body);
    const char *border = tokenHex(roles.border);
    const char *text = tokenHex(roles.text);
    const char *muted = tokenHex(roles.muted);
    const char *selection = tokenHex(roles.selection);
    switch (c) {
        case NoteColor::Blue:
            return {"blue", "天空蓝", body, body, border, text, muted, selection};
        case NoteColor::Green:
            return {"green", "鼠尾草绿", body, body, border, text, muted, selection};
        case NoteColor::Pink:
            return {"pink", "淡樱粉", body, body, border, text, muted, selection};
        case NoteColor::Purple:
            return {"purple", "雾紫", body, body, border, text, muted, selection};
        case NoteColor::White:
            return {"white", "纸白", body, body, border, text, muted, selection};
        case NoteColor::Peach:
            return {"peach", "蜜桃", body, body, border, text, muted, selection};
        case NoteColor::Periwinkle:
            return {"periwinkle", "长春花蓝", body, body, border, text, muted, selection};
        case NoteColor::LightGray:
            return {"lightGray", "浅灰", body, body, border, text, muted, selection};
        case NoteColor::DarkGray:
            return {"darkGray", "深灰", body, body, border, text, muted, selection};
        case NoteColor::Navy:
            return {"navy", "藏青", body, body, border, text, muted, selection};
        case NoteColor::Black:
            return {"black", "墨黑", body, body, border, text, muted, selection};
        case NoteColor::Yellow:
        default:
            return {"yellow", "奶油黄", body, body, border, text, muted, selection};
    }
}

NoteColor ColorTheme::next(NoteColor c) {
    return fromInt((toInt(c) + 1) % ColorCount);
}

NoteColor ColorTheme::fromInt(int v) {
    return v >= 0 && v < ColorCount ? static_cast<NoteColor>(v) : NoteColor::Yellow;
}

int ColorTheme::toInt(NoteColor c) {
    return static_cast<int>(c);
}

QString ColorTheme::windowStyle(NoteColor c) {
    const NoteRoles roles = rolesFor(c);
    const QString body = QLatin1String(tokenHex(roles.body));
    const QString border = QLatin1String(tokenHex(roles.border));
    const QString text = QLatin1String(tokenHex(roles.text));
    const QString muted = QLatin1String(tokenHex(roles.muted));
    const QString selection = QLatin1String(tokenHex(roles.selection));
    const QString hover = rgbaCss(roles.text, 12);
    const QString pressed = rgbaCss(roles.text, 24);
    const QString danger = ThemeManager::instance().color(ds::ColorToken::Danger).name();
    const QString dangerSoft = rgbaCss(ds::ColorToken::Danger, 22);
    const QString focus = ThemeManager::instance().color(ds::ColorToken::Primary).name();

    QString style = QStringLiteral(
        "#NoteWidget{background:transparent;border:0;}"
        "#TitleBar{background:transparent;border:0;}"
        "#NoteWidget QLabel{background:transparent;}"
        "#NoteTitleEdit{background:transparent;border:0;padding:0;margin:0;color:%TEXT%;"
        "selection-background-color:%SELECTION%;selection-color:%TEXT%;}"
        "#NoteTitleEdit:focus{background:transparent;border:0;}"
        "#NoteWidget QTextBrowser,#NoteWidget QTextEdit{background:transparent;color:%TEXT%;border:0;"
        "selection-background-color:%SELECTION%;selection-color:%TEXT%;}"
        "#NoteWidget #DescriptionEditor{selection-background-color:%SELECTION%;padding:0;}"
        "#NoteScheduleButton{background:transparent;border:0;color:%MUTED%;padding:2px 4px;"
        "font-size:8.5pt;text-align:left;}"
        "#NoteScheduleButton:hover{color:%TEXT%;background:%HOVER%;border-radius:4px;}"
        "#NoteScheduleButton:pressed{background:%PRESSED%;border-radius:4px;}"
        "#NoteScheduleButton[overdue=\"true\"]{color:%DANGER%;}"
        "#NoteScheduleButton[overdue=\"true\"]:hover{background:%DANGERSOFT%;}"
        "#NoteStatus{color:%DANGER%;font-size:8.5pt;padding:0 4px;}"
        "#NoteStatus[retryable=\"true\"]{background:%DANGERSOFT%;border-radius:4px;}"
        "#NoteScheduleButton:focus,#NoteFormatButton:focus,#NoteMoreButton:focus,"
        "#TitleBar QToolButton:focus{border:1px solid %FOCUS%;border-radius:4px;}"
        "#NoteFormatButton,#NoteMoreButton{background:transparent;border:0;color:%MUTED%;"
        "padding:0;margin:0;border-radius:5px;}"
        "#NoteFormatButton:hover,#NoteMoreButton:hover{color:%TEXT%;background:%HOVER%;}"
        "#NoteFormatButton:pressed,#NoteMoreButton:pressed{background:%PRESSED%;}"
        "#NoteFormatButton[checked=\"true\"]{color:%TEXT%;background:%HOVER%;}"
        "#TitleBar QToolButton{background:transparent;border:0;color:%MUTED%;padding:0;margin:0;"
        "border-radius:5px;}"
        "#TitleBar QToolButton:hover{color:%TEXT%;background:%HOVER%;}"
        "#TitleBar QToolButton:pressed{background:%PRESSED%;}"
        "#TitleBar QToolButton:checked{color:%TEXT%;background:%HOVER%;}"
        "#NoteWidget QCheckBox{background:transparent;border:0;spacing:0;}"
        "#NoteWidget QCheckBox::indicator{width:17px;height:17px;border:1.5px solid %MUTED%;"
        "border-radius:4px;background:transparent;}"
        "#NoteWidget QCheckBox::indicator:checked{background:%TEXT%;border-color:%TEXT%;}"
        "#NoteWidget #EditorToolbar{background:transparent;border:0;}"
        "#NoteWidget #EditorToolbar QToolButton{border:0;background:transparent;color:%TEXT%;padding:3px;}"
        "#NoteWidget QTabBar{background:transparent;border:0;}"
        "#NoteWidget QTabBar::tab{background:transparent;color:%MUTED%;padding:3px 9px;border:0;}"
        "#NoteWidget QTabBar::tab:selected{color:%TEXT%;border-bottom:1px solid %TEXT%;}"
        "#NoteWidget QScrollBar:vertical{background:transparent;width:5px;}"
        "#NoteWidget QScrollBar::handle:vertical{background:%BORDER%;border-radius:2px;}"
        "#NoteWidget QScrollBar::add-line:vertical,#NoteWidget "
        "QScrollBar::sub-line:vertical{height:0;}");
    applyTemplate(&style, "%TEXT%", text);
    applyTemplate(&style, "%BORDER%", border);
    applyTemplate(&style, "%MUTED%", muted);
    applyTemplate(&style, "%SELECTION%", selection);
    applyTemplate(&style, "%HOVER%", hover);
    applyTemplate(&style, "%PRESSED%", pressed);
    applyTemplate(&style, "%DANGER%", danger);
    applyTemplate(&style, "%DANGERSOFT%", dangerSoft);
    applyTemplate(&style, "%FOCUS%", focus);
    Q_UNUSED(body);
    return style;
}

void ColorTheme::apply(QWidget *window, NoteColor c) {
    if (!window)
        return;
    const Spec s = spec(c);
    window->setStyleSheet(windowStyle(c));
    QPalette palette = window->palette();
    const QColor body = QColor(s.body);
    const QColor text = QColor(s.text);
    palette.setColor(QPalette::Window, body);
    palette.setColor(QPalette::Base, body);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::Highlight, QColor(s.selection));
    palette.setColor(QPalette::HighlightedText, text);
    kl::setPlaceholderTextColor(palette, QColor(s.barText));
    window->setPalette(palette);
}

} // namespace kl
