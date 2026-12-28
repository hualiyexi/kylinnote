#pragma once
// 设计令牌单一真源。
//
// 分层（借鉴 CaseLawLibrary / public-interest-litigation-fund 的 tokens→theme→base 三层）：
//   ds::raw       原料层：裸色值 QRgb，唯一允许出现字面量的地方，业务禁引用。
//   ds::semantic  语义层：ColorToken 枚举 + 每主题值表，业务唯一入口。
//   ds::component 组件层：由语义色派生的组合（如标签三件套）。
//
// 主题变体 = 同一 ColorToken 键、每主题一张稀疏 delta 表（等价前端 [data-theme] 覆盖块）。
// 新增语义色：在 ColorToken 末尾追加（Count 之前），编译器会强制补齐所有主题表。
#include <QColor>
#include <QHash>
#include <array>

namespace kl {
namespace ds {

// ---------------------------------------------------------------------------
// 原料层：裸色值。只有本命名空间允许出现颜色字面量。
// 浅色值来源：考据静态资源（default_theme 色值）与 Web 现场实测；资料只在本机，未入库。
// 深色值为 KylinMemo 自定，非滴答实测（考据无深色色值证据）。
// ---------------------------------------------------------------------------
namespace raw {
// 中性
constexpr QRgb White = 0xFFFFFFFF;
constexpr QRgb Black = 0xFF191919;
// 品牌主色（考据 primary_blue_100 = #4772FA）
constexpr QRgb Primary = 0xFF4772FA;
constexpr QRgb PrimaryHover = 0xFF3A63E0;   // 由主色加深，hover/pressed
constexpr QRgb PrimarySoft = 0xFFEAF0FF;    // 选中底（主色极浅）
// 功能色（考据 PriorityHighColor/OutDateColor=#E13E39、PriorityMiddleColor=#FAA80C）
constexpr QRgb Danger = 0xFFE13E39;
constexpr QRgb Warning = 0xFFFAA80C;
constexpr QRgb Success = 0xFF2FA84F;
constexpr QRgb Info = 0xFF4772FA;
// 浅色中性阶
constexpr QRgb L_Text = 0xFF20242C;
constexpr QRgb L_TextSecondary = 0xFF6B7484;
constexpr QRgb L_TextTertiary = 0xFFAEB5C0;
constexpr QRgb L_Surface = 0xFFFEFEFE;
constexpr QRgb L_Bg = 0xFFF5F7FC;
constexpr QRgb L_Sidebar = 0xFFFBFBFB;
constexpr QRgb L_RailBg = 0xFFF5F5F5;
constexpr QRgb L_SidebarHover = 0xFFEBEFF8;
constexpr QRgb L_Hover = 0xFFF2F4F8;
constexpr QRgb L_Field = 0xFFF2F4F8;
constexpr QRgb L_FieldHover = 0xFFECEFF5;
constexpr QRgb L_Border = 0xFFE4E8F0;
constexpr QRgb L_Divider = 0xFFEDF0F5;
constexpr QRgb L_MenuBg = 0xFFFFFFFF;
constexpr QRgb L_MenuHover = 0xFFF2F4F8;
constexpr QRgb L_Disabled = 0xFFA8A8A8;  // 考据 disabled #a8a8a8
constexpr QRgb L_Scrollbar = 0xFFD9DFEA;
constexpr QRgb L_ScrollbarHover = 0xFFC2CCDD;
constexpr QRgb L_RowHover = 0xFFF5F5F5;
constexpr QRgb L_RowSelected = 0xFFF0F0F0;
constexpr QRgb L_QuickAddBg = 0xFFF7F7F7;
constexpr QRgb L_TooltipBg = 0xE6191919;
// 深色中性阶（KylinMemo 自定）
constexpr QRgb D_Text = 0xFFE8EAED;
constexpr QRgb D_TextSecondary = 0xFF9AA0A6;
constexpr QRgb D_TextTertiary = 0xFF6B7078;
constexpr QRgb D_Surface = 0xFF191919;
constexpr QRgb D_Bg = 0xFF16181C;
constexpr QRgb D_Sidebar = 0xFF191919;
constexpr QRgb D_RailBg = 0xFF242424;
constexpr QRgb D_SidebarHover = 0xFF262A31;
constexpr QRgb D_Hover = 0xFF262A31;
constexpr QRgb D_Field = 0xFF262A31;
constexpr QRgb D_FieldHover = 0xFF2E333B;
constexpr QRgb D_Border = 0xFF343943;
constexpr QRgb D_Divider = 0xFF2A2E36;
constexpr QRgb D_MenuBg = 0xFF24272E;
constexpr QRgb D_MenuHover = 0xFF2E333B;
constexpr QRgb D_Disabled = 0xFF5A5F68;
constexpr QRgb D_Scrollbar = 0xFF3A3F49;
constexpr QRgb D_ScrollbarHover = 0xFF4A505C;
constexpr QRgb D_RowHover = 0xFF222222;
constexpr QRgb D_RowSelected = 0xFF2B2B2B;
constexpr QRgb D_TooltipBg = 0xFF2C2C2C;
constexpr QRgb D_PrimarySoft = 0xFF2A3350;  // 深色选中底
// 桌面便签十二色纸面（0–5 保持既有 NoteColor 整数与色值，6–11 追加；颜色为产品数据，不随主题变化）
constexpr QRgb NoteYellowBody = 0xFFFFF4BF;
constexpr QRgb NoteYellowBorder = 0xFFF0D889;
constexpr QRgb NoteYellowText = 0xFF37342A;
constexpr QRgb NoteYellowMuted = 0xFF82734B;
constexpr QRgb NoteYellowSelection = 0xFFE5CF86;
constexpr QRgb NoteBlueBody = 0xFFE0EEF8;
constexpr QRgb NoteBlueBorder = 0xFFBDD5E8;
constexpr QRgb NoteBlueText = 0xFF263640;
constexpr QRgb NoteBlueMuted = 0xFF5A7383;
constexpr QRgb NoteBlueSelection = 0xFFBAD5E9;
constexpr QRgb NoteGreenBody = 0xFFE5F1DE;
constexpr QRgb NoteGreenBorder = 0xFFC4DAB8;
constexpr QRgb NoteGreenText = 0xFF2C392B;
constexpr QRgb NoteGreenMuted = 0xFF657B5D;
constexpr QRgb NoteGreenSelection = 0xFFC2DAB4;
constexpr QRgb NotePinkBody = 0xFFF9E8EE;
constexpr QRgb NotePinkBorder = 0xFFE7C9D4;
constexpr QRgb NotePinkText = 0xFF423039;
constexpr QRgb NotePinkMuted = 0xFF8C6877;
constexpr QRgb NotePinkSelection = 0xFFE7C8D6;
constexpr QRgb NotePurpleBody = 0xFFEDE8F7;
constexpr QRgb NotePurpleBorder = 0xFFD4C9E7;
constexpr QRgb NotePurpleText = 0xFF373043;
constexpr QRgb NotePurpleMuted = 0xFF776B8C;
constexpr QRgb NotePurpleSelection = 0xFFD2C6E5;
constexpr QRgb NoteWhiteBody = 0xFFFFFFFF;
constexpr QRgb NoteWhiteBorder = 0xFFE4E7ED;
constexpr QRgb NoteWhiteText = 0xFF292D35;
constexpr QRgb NoteWhiteMuted = 0xFF828A98;
constexpr QRgb NoteWhiteSelection = 0xFFD5E0F5;
constexpr QRgb NotePeachBody = 0xFFFFD4C4;
constexpr QRgb NotePeachBorder = 0xFFF0B6A6;
constexpr QRgb NotePeachText = 0xFF423029;
constexpr QRgb NotePeachMuted = 0xFF8D6A5E;
constexpr QRgb NotePeachSelection = 0xFFF2B9A9;
constexpr QRgb NotePeriwinkleBody = 0xFFC4D4FF;
constexpr QRgb NotePeriwinkleBorder = 0xFFA8BCF0;
constexpr QRgb NotePeriwinkleText = 0xFF27334F;
constexpr QRgb NotePeriwinkleMuted = 0xFF62749B;
constexpr QRgb NotePeriwinkleSelection = 0xFFA9BDF2;
constexpr QRgb NoteLightGrayBody = 0xFFEEEEEE;
constexpr QRgb NoteLightGrayBorder = 0xFFD8DADF;
constexpr QRgb NoteLightGrayText = 0xFF303237;
constexpr QRgb NoteLightGrayMuted = 0xFF757880;
constexpr QRgb NoteLightGraySelection = 0xFFD3DDF2;
constexpr QRgb NoteDarkGrayBody = 0xFF3D3F45;
constexpr QRgb NoteDarkGrayBorder = 0xFF2C2E33;
constexpr QRgb NoteDarkGrayText = 0xFFF0F1F3;
constexpr QRgb NoteDarkGrayMuted = 0xFFB1B4BC;
constexpr QRgb NoteDarkGraySelection = 0xFF5B5F68;
constexpr QRgb NoteNavyBody = 0xFF152240;
constexpr QRgb NoteNavyBorder = 0xFF0C1730;
constexpr QRgb NoteNavyText = 0xFFEEF2FB;
constexpr QRgb NoteNavyMuted = 0xFF98A7C4;
constexpr QRgb NoteNavySelection = 0xFF34466F;
constexpr QRgb NoteBlackBody = 0xFF1F2126;
constexpr QRgb NoteBlackBorder = 0xFF121318;
constexpr QRgb NoteBlackText = 0xFFF0F1F3;
constexpr QRgb NoteBlackMuted = 0xFFA5A8B0;
constexpr QRgb NoteBlackSelection = 0xFF3B3E46;
}  // namespace raw

// ---------------------------------------------------------------------------
// 语义层：业务唯一入口。
// ---------------------------------------------------------------------------
enum class ColorToken : int {
    Text, TextSecondary, TextTertiary, OnPrimary,
    Primary, PrimaryHover, PrimarySoft, FocusRing,
    Bg, Surface, SurfaceHover, Border, Divider,
    Sidebar, SidebarHover, SidebarText,
    Field, FieldHover,
    MenuBg, MenuHover, MenuText, MenuDisabled,
    Hover, Selection,
    Danger, Warning, Success, Info,
    DangerBg, WarningBg, SuccessBg, InfoBg,
    PriorityHigh, PriorityMedium, PriorityLow,
    Overdue,
    Scrollbar, ScrollbarHover,
    TooltipBg, TooltipText,
    DetailDivider,
    HighlightYellow, HighlightGreen, HighlightBlue, HighlightPink, HighlightPurple,
    WindowBorder, Shadow,
    RowHover, RowSelected,
    RailBg,
    QuickAddBg,
    NoteYellow, NoteYellowBorder, NoteYellowText, NoteYellowMuted, NoteYellowSelection,
    NoteBlue, NoteBlueBorder, NoteBlueText, NoteBlueMuted, NoteBlueSelection,
    NoteGreen, NoteGreenBorder, NoteGreenText, NoteGreenMuted, NoteGreenSelection,
    NotePink, NotePinkBorder, NotePinkText, NotePinkMuted, NotePinkSelection,
    NotePurple, NotePurpleBorder, NotePurpleText, NotePurpleMuted, NotePurpleSelection,
    NoteWhite, NoteWhiteBorder, NoteWhiteText, NoteWhiteMuted, NoteWhiteSelection,
    NotePeach, NotePeachBorder, NotePeachText, NotePeachMuted, NotePeachSelection,
    NotePeriwinkle, NotePeriwinkleBorder, NotePeriwinkleText, NotePeriwinkleMuted, NotePeriwinkleSelection,
    NoteLightGray, NoteLightGrayBorder, NoteLightGrayText, NoteLightGrayMuted, NoteLightGraySelection,
    NoteDarkGray, NoteDarkGrayBorder, NoteDarkGrayText, NoteDarkGrayMuted, NoteDarkGraySelection,
    NoteNavy, NoteNavyBorder, NoteNavyText, NoteNavyMuted, NoteNavySelection,
    NoteBlack, NoteBlackBorder, NoteBlackText, NoteBlackMuted, NoteBlackSelection,
    Count
};

enum class Theme : int { Light = 0, Dark = 1, Count };

// 每主题一张完整值表（键 = ColorToken）。稀疏覆盖的简洁性由填表函数保证。
using ColorTable = std::array<QRgb, static_cast<size_t>(ColorToken::Count)>;

const ColorTable& colorTable(Theme theme);
QColor color(ColorToken token, Theme theme);

}  // namespace ds
}  // namespace kl
