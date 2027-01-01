#!/usr/bin/env python3
"""从同一品牌母版生成 Qt / Web / site / Linux / Windows 全部品牌资源（仅本地，无外网、无第三方素材）。

主图标母版：src/resources/icons/kylinmemo.svg（Taskfold 折纸对勾：#155AEF 蓝底圆角方 + 白色双折面，
纯 presentation 属性，Qt 5.5 / 5.12 与 Chrome 78 通用）。
三色与无背景单色母版（均为同一折纸几何、完全透明背景、短臂 68% 不透明度）：
  src/resources/icons/kylinmemo-tray-black.svg（#000000 黑色）
  src/resources/icons/kylinmemo-tray-white.svg（#FFFFFF 白色）
  src/resources/icons/kylinmemo-cinnabar.svg（#D93829 朱砂红）
  src/resources/icons/kylinmemo-transparent.svg（#155AEF 品牌蓝、无方底的无背景版）

派生产物（全部入库，构建期无需 Python / QtSvg 工具）：
  - Qt / Linux / Web / site 共用同一 SVG：
      src/resources/icons/kylinmemo.svg（母版本体，CMake 已安装到 hicolor/scalable/apps）
      web/src/logo.svg（逐字节同母版；ProfileAvatar.vue 默认头像/品牌 Logo 引用，index.html 另引用 PNG favicon）
      server/site/assets/kylinmemo.svg（逐字节同母版；官网与 /s/ 页头、主图与 favicon 引用）
  - Linux hicolor PNG（无 qsvgicon 环境下麒麟 UKUI 菜单/桌面兜底）：
      src/resources/icons/hicolor/<N>x<N>/apps/kylinmemo.png
  - Web favicon PNG（Chromium 78 对 SVG favicon 支持不稳定）：
      web/src/favicon.png（32x32）
  - Windows 多尺寸 ICO（EXE 资源与 Inno SetupIconFile 共用）：
      packaging/windows/kylinmemo.ico（16/24/32/48/64/128/256，PNG 压缩帧，32bpp ARGB）
  - Qt 运行时内嵌图标数据头（默认应用/托盘/提醒窗图标，白标未配置或失效时的默认品牌图标）：
      src/app/BrandingLogoData.h
  - 原生托盘黑白单色变体内嵌图标数据头（仅用户显式选择托盘单色变体时使用）：
      src/app/TrayIconData.h
  - WebUI 内置头像候选 SVG（与上述单色母版逐字节一致）及无背景版 256px PNG：
      web/src/assets/avatars/qilin-memo--{black,white,cinnabar,transparent}.svg
      src/resources/icons/kylinmemo-transparent.png（256x256 RGBA，无背景）

依赖：Python 3 标准库 + Qt 5.12 开发环境（用于编译一次临时 QSvgRenderer 辅助程序）。
查找 Qt 顺序：--qmake 参数 > QMAKE 环境变量 > PATH 中 qmake > Windows 仓库 .tools 下 Qt 5.12.8。
"""

import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MASTER = ROOT / "src" / "resources" / "icons" / "kylinmemo.svg"
TRAY_BLACK_SVG = ROOT / "src" / "resources" / "icons" / "kylinmemo-tray-black.svg"
TRAY_WHITE_SVG = ROOT / "src" / "resources" / "icons" / "kylinmemo-tray-white.svg"
CINNABAR_SVG = ROOT / "src" / "resources" / "icons" / "kylinmemo-cinnabar.svg"
TRANSPARENT_SVG = ROOT / "src" / "resources" / "icons" / "kylinmemo-transparent.svg"
TRANSPARENT_PNG_SIZE = 256

# Linux hicolor 覆盖常见麒麟 UKUI / KDE / GTK 菜单尺寸。
HICOLOR_SIZES = [16, 22, 24, 32, 48, 64, 128, 256]
# Windows EXE / Inno 与内嵌 QIcon 的多尺寸集合。
WINDOWS_ICO_SIZES = [16, 24, 32, 48, 64, 128, 256]
EMBEDDED_QT_SIZES = [16, 24, 32, 48, 64, 128, 256]
TRAY_ICON_SIZES = [16, 24, 32, 48, 64]
WEB_FAVICON_SIZE = 32

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def find_qmake(explicit):
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    if os.environ.get("QMAKE"):
        candidates.append(Path(os.environ["QMAKE"]))
    on_path = shutil.which("qmake")
    if on_path:
        candidates.append(Path(on_path))
    candidates.append(ROOT / ".tools" / "Qt" / "5.12.8" / "mingw73_64" / "bin" / "qmake.exe")
    candidates.append(ROOT / ".tools" / "Qt" / "5.12.8" / "mingw73_64" / "bin" / "qmake")
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise SystemExit("未找到 qmake：请用 --qmake 指定 Qt 5.12 qmake 路径")


def qmake_query(qmake, key):
    out = subprocess.check_output([str(qmake), "-query", key], stderr=subprocess.STDOUT)
    return Path(out.decode("utf-8", errors="replace").strip()).resolve()


def find_compiler(explicit):
    if explicit:
        return explicit
    if os.environ.get("CXX"):
        return os.environ["CXX"]
    for name in ("g++", "g++-9", "g++-7"):
        found = shutil.which(name)
        if found:
            return found
    local_gxx = ROOT / ".tools" / "Qt" / "Tools" / "mingw730_64" / "bin" / "g++.exe"
    if local_gxx.is_file():
        return str(local_gxx)
    raise SystemExit("未找到 g++：请用 --cxx 指定与 Qt 匹配的 C++ 编译器")


def build_svg_renderer(qmake, cxx, work_dir):
    headers = qmake_query(qmake, "QT_INSTALL_HEADERS")
    libs = qmake_query(qmake, "QT_INSTALL_LIBS")
    source = ROOT / "tools" / "brand" / "svg_render.cpp"
    exe = work_dir / ("svg_render.exe" if os.name == "nt" else "svg_render")
    cmd = [
        str(cxx), "-std=c++14", "-O2", "-fPIC", str(source), "-o", str(exe),
        "-I" + str(headers),
        "-I" + str(headers / "QtCore"),
        "-I" + str(headers / "QtGui"),
        "-I" + str(headers / "QtSvg"),
        "-L" + str(libs),
        "-lQt5Svg", "-lQt5Gui", "-lQt5Core",
    ]
    subprocess.run(cmd, check=True)
    return exe, libs


def render_into(renderer, qt_lib_dir, svg_path, sizes, out_dir):
    out_dir.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    if os.name == "nt":
        qt_bin = qt_lib_dir.parent / "bin"
        env["PATH"] = str(qt_bin) + os.pathsep + str(qt_lib_dir) + os.pathsep + env.get("PATH", "")
    else:
        env["LD_LIBRARY_PATH"] = str(qt_lib_dir) + os.pathsep + env.get("LD_LIBRARY_PATH", "")
    cmd = [str(renderer), str(svg_path), str(out_dir)] + [str(s) for s in sorted(set(sizes))]
    subprocess.run(cmd, env=env, check=True)
    result = {}
    for size in sorted(set(sizes)):
        path = out_dir / ("icon-%d.png" % size)
        data = path.read_bytes()
        if not data.startswith(PNG_SIGNATURE):
            raise SystemExit("渲染产物不是有效 PNG：%s" % path)
        result[size] = data
    return result


def write_bytes(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    print("wrote %-58s %7d bytes" % (path.relative_to(ROOT), len(data)))


def write_text(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    print("wrote %-58s %7d bytes" % (path.relative_to(ROOT), len(text.encode("utf-8"))))


def make_ico(png_by_size, sizes):
    """手工拼 Windows 多尺寸 ICO（Vista+ PNG 压缩帧，windres 与 Inno 6 均支持）。"""
    header_size = 6 + 16 * len(sizes)
    offset = header_size
    entries = []
    blobs = []
    for size in sizes:
        data = png_by_size[size]
        width_byte = 0 if size >= 256 else size
        height_byte = 0 if size >= 256 else size
        entries.append(struct.pack("<BBBBHHII", width_byte, height_byte, 0, 0, 1, 32, len(data), offset))
        blobs.append(data)
        offset += len(data)
    return struct.pack("<HHH", 0, 1, len(sizes)) + b"".join(entries) + b"".join(blobs)


def format_c_array(name, data):
    lines = ["static const unsigned char %s[] = {" % name]
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        lines.append("    " + ", ".join("0x%02x" % b for b in chunk) + ",")
    lines.append("};")
    return "\n".join(lines)


def make_brand_header(png_by_size, sizes):
    parts = [
        "// 由 tools/brand/generate_brand_assets.py 从 src/resources/icons/kylinmemo.svg 生成，请勿手改。",
        "// 母版为 Taskfold 折纸对勾（#155AEF 蓝底圆角方 + 白色双折面）。内嵌多尺寸 PNG 使 Qt 默认图标不依赖 qsvgicon 插件。",
        "#pragma once",
        "#include <cstddef>",
        "",
        "namespace kl {",
        "namespace Branding {",
        "namespace detail {",
        "",
        "struct EmbeddedIconPng {",
        "    int size;",
        "    const unsigned char *data;",
        "    std::size_t byteSize;",
        "};",
        "",
    ]
    for size in sizes:
        parts.append(format_c_array("kBrandIconPng%d" % size, png_by_size[size]))
        parts.append("")
    parts.append("static const EmbeddedIconPng kBrandIconPngs[] = {")
    for size in sizes:
        name = "kBrandIconPng%d" % size
        parts.append("    {%d, %s, sizeof(%s)}," % (size, name, name))
    parts += [
        "};",
        "",
        "} // namespace detail",
        "} // namespace Branding",
        "} // namespace kl",
        "",
    ]
    return "\n".join(parts)


def make_tray_header(black_pngs, white_pngs, sizes):
    parts = [
        "// 由 tools/brand/generate_brand_assets.py 从 src/resources/icons/kylinmemo-tray-black.svg",
        "// 与 kylinmemo-tray-white.svg 生成，请勿手改。",
        "// 原生托盘单色变体内嵌 PNG（仅用户显式选择黑白托盘图标时使用；默认仍走 Branding::effectiveAppIcon()）。",
        "// 预光栅化多尺寸 PNG 使托盘切换不依赖 qsvgicon 插件，Windows 与麒麟 UKUI 均可直接解码。",
        "#pragma once",
        "#include <cstddef>",
        "",
        "namespace kl {",
        "namespace TrayIconDetail {",
        "",
        "struct EmbeddedTrayIconPng {",
        "    int size;",
        "    const unsigned char *data;",
        "    std::size_t byteSize;",
        "};",
        "",
    ]
    for prefix, pngs in (("kTrayBlackPng", black_pngs), ("kTrayWhitePng", white_pngs)):
        for size in sizes:
            parts.append(format_c_array("%s%d" % (prefix, size), pngs[size]))
            parts.append("")
    parts.append("static const EmbeddedTrayIconPng kTrayBlackIconPngs[] = {")
    for size in sizes:
        name = "kTrayBlackPng%d" % size
        parts.append("    {%d, %s, sizeof(%s)}," % (size, name, name))
    parts.append("};")
    parts.append("")
    parts.append("static const EmbeddedTrayIconPng kTrayWhiteIconPngs[] = {")
    for size in sizes:
        name = "kTrayWhitePng%d" % size
        parts.append("    {%d, %s, sizeof(%s)}," % (size, name, name))
    parts.append("};")
    parts.append("")
    parts += [
        "} // namespace TrayIconDetail",
        "} // namespace kl",
        "",
    ]
    return "\n".join(parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qmake", help="Qt 5.12 qmake 路径")
    parser.add_argument("--cxx", help="C++ 编译器路径（默认 g++/CXX）")
    args = parser.parse_args()

    master_bytes = MASTER.read_bytes()
    qmake = find_qmake(args.qmake)
    cxx = find_compiler(args.cxx)
    print("master:      %s" % MASTER.relative_to(ROOT))
    print("tray black:  %s" % TRAY_BLACK_SVG.relative_to(ROOT))
    print("tray white:  %s" % TRAY_WHITE_SVG.relative_to(ROOT))
    print("cinnabar:    %s" % CINNABAR_SVG.relative_to(ROOT))
    print("transparent: %s" % TRANSPARENT_SVG.relative_to(ROOT))
    print("qmake:       %s" % qmake)
    print("cxx:         %s" % cxx)

    with tempfile.TemporaryDirectory(prefix="kylinmemo-brand-") as tmp:
        tmp_path = Path(tmp)
        renderer, qt_libs = build_svg_renderer(qmake, cxx, tmp_path)
        needed = set(HICOLOR_SIZES) | set(WINDOWS_ICO_SIZES) | set(EMBEDDED_QT_SIZES) | {WEB_FAVICON_SIZE}
        pngs = render_into(renderer, qt_libs, MASTER, needed, tmp_path / "png")
        tray_black = render_into(renderer, qt_libs, TRAY_BLACK_SVG, TRAY_ICON_SIZES, tmp_path / "tray-black")
        tray_white = render_into(renderer, qt_libs, TRAY_WHITE_SVG, TRAY_ICON_SIZES, tmp_path / "tray-white")
        transparent = render_into(renderer, qt_libs, TRANSPARENT_SVG, [TRANSPARENT_PNG_SIZE], tmp_path / "transparent")

    # 1) 同一 SVG 母版逐字节同步到 Web 与官网资源（Qt/Linux 直接使用母版路径）。
    write_bytes(ROOT / "web" / "src" / "logo.svg", master_bytes)
    write_bytes(ROOT / "server" / "site" / "assets" / "kylinmemo.svg", master_bytes)
    write_bytes(ROOT / "src" / "resources" / "icons" / "kylinmemo-transparent.png",
                transparent[TRANSPARENT_PNG_SIZE])

    # 单色 SVG 同步为 WebUI 内置头像素材（同一折纸几何的显式填充版，逐字节复制不漂移）。
    for master_svg, avatar_name in (
        (TRAY_BLACK_SVG, "qilin-memo-black.svg"),
        (TRAY_WHITE_SVG, "qilin-memo-white.svg"),
        (CINNABAR_SVG, "qilin-memo-cinnabar.svg"),
        (TRANSPARENT_SVG, "qilin-memo-transparent.svg"),
    ):
        write_bytes(ROOT / "web" / "src" / "assets" / "avatars" / avatar_name, master_svg.read_bytes())

    # 2) Linux hicolor PNG 多尺寸。
    for size in HICOLOR_SIZES:
        target = ROOT / "src" / "resources" / "icons" / "hicolor" / ("%dx%d" % (size, size)) / "apps" / "kylinmemo.png"
        write_bytes(target, pngs[size])

    # 3) Web 32x32 PNG favicon（供 Chromium 78 使用），官网同步一份 PNG favicon 资源。
    write_bytes(ROOT / "web" / "src" / "favicon.png", pngs[WEB_FAVICON_SIZE])
    write_bytes(ROOT / "server" / "site" / "assets" / "favicon-32.png", pngs[WEB_FAVICON_SIZE])

    # 4) Windows 多尺寸 ICO（EXE .rc 与 Inno SetupIconFile 共用）。
    write_bytes(ROOT / "packaging" / "windows" / "kylinmemo.ico", make_ico(pngs, WINDOWS_ICO_SIZES))

    # 5) Qt 运行时内嵌默认品牌图标数据与原生托盘黑白变体图标数据。
    write_text(ROOT / "src" / "app" / "BrandingLogoData.h", make_brand_header(pngs, EMBEDDED_QT_SIZES))
    write_text(ROOT / "src" / "app" / "TrayIconData.h", make_tray_header(tray_black, tray_white, TRAY_ICON_SIZES))
    print("done: all brand assets generated from local master SVGs")


if __name__ == "__main__":
    main()
