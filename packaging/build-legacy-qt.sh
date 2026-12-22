#!/usr/bin/env bash
# Build the Qt 5.12.8 subset used by the bundled Linux package on a legacy
# userspace (Ubuntu 16.04 / glibc 2.23 / GCC 5). The resulting Qt libraries
# must not reference symbols newer than the oldest supported Kylin system.
set -euo pipefail

PREFIX=""
WORK_DIR=""
DOWNLOAD_DIR=""
JOBS="${CMAKE_BUILD_PARALLEL_LEVEL:-}"
QT_VERSION="5.12.8"
QTBASE_SHA256="f6ecf82d022ab0e11072d2994a4e5dc8736203edd1456151d3cb7f9e3d05ef66"
QTSVG_SHA256="a60ab66e44d440d88f9f278d978a6bf6ff539d516090b1a54510cf6674ae4ba3"
FCITX_VERSION="1.2.4"
FCITX_SHA256="55324d93801c1189366519a3888a9703a4f57d32152cfedd68c311413775da72"

usage() {
    printf '%s\n' \
        'Usage: bash packaging/build-legacy-qt.sh [--prefix DIR] [--work-dir DIR]' \
        '       [--download-dir DIR] [--jobs N]' \
        'Builds qmake + Qt 5.12.8 (qtbase, qtsvg) and the fcitx input-context' \
        'plugin for the legacy Linux bundle.'
}
die() { echo "ERROR: $*" >&2; exit 1; }
while (($#)); do
    case "$1" in
        --prefix|--work-dir|--download-dir|--jobs)
            (($# >= 2)) || die "$1 requires a value"
            [[ -n "$2" ]] || die "$1 requires a nonempty value"
            case "$1" in
                --prefix) PREFIX="$2";;
                --work-dir) WORK_DIR="$2";;
                --download-dir) DOWNLOAD_DIR="$2";;
                --jobs) JOBS="$2";;
            esac
            shift 2;;
        -h|--help) usage; exit 0;;
        *) die "Unknown argument: $1";;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"
PREFIX="${PREFIX:-$PROJECT_DIR/build-qt-legacy/qt-$QT_VERSION}"
WORK_DIR="${WORK_DIR:-/tmp/build-legacy-qt-$QT_VERSION}"
DOWNLOAD_DIR="${DOWNLOAD_DIR:-${KYLINLIST_QT_DOWNLOAD_DIR:-$WORK_DIR/downloads}}"
if [[ -z "$JOBS" ]]; then
    command -v nproc >/dev/null || die 'Missing tool: nproc (or specify --jobs)'
    JOBS="$(nproc)"
fi
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || die '--jobs must be a positive integer'

# The legacy build must stay on the oldest supported glibc baseline. Building
# on a newer distribution would silently raise GLIBC_* requirements.
[[ -r /etc/os-release ]] || die 'Cannot read /etc/os-release'
# shellcheck disable=SC1091
. /etc/os-release
[[ "${ID:-}" == ubuntu && "${VERSION_ID:-}" == 16.04 ]] \
    || die "Legacy Qt must be built on Ubuntu 16.04 (found ${PRETTY_NAME:-unknown})"
GLIBC_VERSION="$(ldd --version | sed -n '1s/.* \([0-9][0-9.]*\)$/\1/p')"
[[ "$GLIBC_VERSION" == 2.23 ]] || die "Legacy Qt requires glibc 2.23 (found $GLIBC_VERSION)"
for tool in curl tar sha256sum make g++ perl pkg-config cmake; do
    command -v "$tool" >/dev/null || die "Missing tool: $tool"
done

qtbase_prefix_ready() {
    local qmake="$PREFIX/bin/qmake"
    [[ -x "$qmake" ]] || return 1
    [[ "$("$qmake" -query QT_VERSION 2>/dev/null)" == "$QT_VERSION" ]] || return 1
    local relative
    for relative in \
        lib/libQt5Core.so.5 lib/libQt5Gui.so.5 lib/libQt5Widgets.so.5 \
        lib/libQt5Sql.so.5 lib/libQt5Network.so.5 lib/libQt5DBus.so.5 \
        lib/libQt5Test.so.5 \
        include/QtCore/QCoreApplication include/QtWidgets/QApplication \
        include/QtSql/QSqlDatabase include/QtNetwork/QNetworkAccessManager \
        plugins/platforms/libqxcb.so plugins/sqldrivers/libqsqlite.so; do
        [[ -e "$PREFIX/$relative" ]] || return 1
    done
    return 0
}
qtsvg_prefix_ready() {
    local relative
    for relative in \
        lib/libQt5Svg.so.5 include/QtSvg/QSvgRenderer \
        plugins/imageformats/libqsvg.so plugins/iconengines/libqsvgicon.so; do
        [[ -e "$PREFIX/$relative" ]] || return 1
    done
    return 0
}
fcitx_prefix_ready() {
    [[ -e "$PREFIX/plugins/platforminputcontexts/libfcitxplatforminputcontextplugin.so" ]]
}
qt_prefix_ready() {
    qtbase_prefix_ready && qtsvg_prefix_ready && fcitx_prefix_ready
}
if qt_prefix_ready; then
    echo "==> Reusing Qt $QT_VERSION at $PREFIX"
    exit 0
fi

mkdir -p -- "$PREFIX" "$WORK_DIR" "$DOWNLOAD_DIR"
SOURCE_ROOT="$WORK_DIR/src"
mkdir -p -- "$SOURCE_ROOT"

fetch_source() {
    local url="$1" expected="$2" target="$3"
    if [[ -f "$target" ]] && printf '%s  %s\n' "$expected" "$target" | sha256sum -c - >/dev/null 2>&1; then
        return 0
    fi
    local partial="$target.part"
    rm -f -- "$partial"
    echo "==> Downloading $url"
    curl --fail --location --retry 5 --retry-delay 2 --connect-timeout 20 \
        --silent --show-error -o "$partial" "$url"
    printf '%s  %s\n' "$expected" "$partial" | sha256sum -c -
    mv -f -- "$partial" "$target"
}

QTBASE_ARCHIVE="$DOWNLOAD_DIR/qtbase-$QT_VERSION.tar.gz"
QTSVG_ARCHIVE="$DOWNLOAD_DIR/qtsvg-$QT_VERSION.tar.gz"
if ! qtbase_prefix_ready; then
    fetch_source "https://codeload.github.com/qt/qtbase/tar.gz/refs/tags/v$QT_VERSION" \
        "$QTBASE_SHA256" "$QTBASE_ARCHIVE"
    echo "==> Extracting qtbase $QT_VERSION"
    rm -rf -- "$SOURCE_ROOT/qtbase-$QT_VERSION"
    tar -xzf "$QTBASE_ARCHIVE" -C "$SOURCE_ROOT"
    # GitHub source archives omit the syncqt-generated include/ symlinks and
    # .git; Qt's configure only invokes syncqt for a git checkout, so mark this
    # tree as one to generate qmake's bootstrap headers.
    mkdir -p -- "$SOURCE_ROOT/qtbase-$QT_VERSION/.git"

    echo "==> Configuring qtbase $QT_VERSION (glibc $GLIBC_VERSION)"
    BUILD_QTBASE="$WORK_DIR/build-qtbase"
    rm -rf -- "$BUILD_QTBASE"
    mkdir -p -- "$BUILD_QTBASE"
    cd "$BUILD_QTBASE"
    # -no-opengl removes libGL/libEGL from the runtime dependency surface: the
    # app only uses raster QWidget painting. -openssl-linked keeps HTTPS
    # support and makes libssl/libcrypto visible to the bundle collector.
    "$SOURCE_ROOT/qtbase-$QT_VERSION/configure" \
        -prefix "$PREFIX" \
        -opensource -confirm-license -release \
        -nomake examples -nomake tests \
        -no-opengl \
        -openssl-linked \
        -system-sqlite \
        -icu \
        -dbus-linked

    echo "==> Building qtbase"
    make -j"$JOBS"
    make install
fi

if ! qtsvg_prefix_ready; then
    fetch_source "https://codeload.github.com/qt/qtsvg/tar.gz/refs/tags/v$QT_VERSION" \
        "$QTSVG_SHA256" "$QTSVG_ARCHIVE"
    echo "==> Extracting qtsvg $QT_VERSION"
    rm -rf -- "$SOURCE_ROOT/qtsvg-$QT_VERSION"
    tar -xzf "$QTSVG_ARCHIVE" -C "$SOURCE_ROOT"
    # Same as qtbase: without a .git marker qmake assumes the archive already
    # ships include/QtSvg, so it skips syncqt and installs no public headers.
    mkdir -p -- "$SOURCE_ROOT/qtsvg-$QT_VERSION/.git"

    echo "==> Building qtsvg $QT_VERSION"
    BUILD_QTSVG="$WORK_DIR/build-qtsvg"
    rm -rf -- "$BUILD_QTSVG"
    mkdir -p -- "$BUILD_QTSVG"
    cd "$BUILD_QTSVG"
    "$PREFIX/bin/qmake" "$SOURCE_ROOT/qtsvg-$QT_VERSION/qtsvg.pro"
    make -j"$JOBS"
    make install
fi

FCITX_ARCHIVE="$DOWNLOAD_DIR/fcitx-qt5-$FCITX_VERSION.tar.gz"
if ! fcitx_prefix_ready; then
    fetch_source "https://codeload.github.com/fcitx/fcitx-qt5/tar.gz/refs/tags/$FCITX_VERSION" \
        "$FCITX_SHA256" "$FCITX_ARCHIVE"
    echo "==> Extracting fcitx-qt5 $FCITX_VERSION"
    rm -rf -- "$SOURCE_ROOT/fcitx-qt5-$FCITX_VERSION"
    tar -xzf "$FCITX_ARCHIVE" -C "$SOURCE_ROOT"

    echo "==> Building fcitx-qt5 $FCITX_VERSION input-context plugin"
    BUILD_FCITX="$WORK_DIR/build-fcitx-qt5"
    rm -rf -- "$BUILD_FCITX"
    mkdir -p -- "$BUILD_FCITX"
    cd "$BUILD_FCITX"
    # Only the Qt platform input-context plugin is needed. It talks to the
    # system fcitx daemon over D-Bus and works with early Kylin desktops that
    # use fcitx instead of ibus.
    cmake \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_QTPLUGINDIR="$PREFIX/plugins" \
        -DCMAKE_PREFIX_PATH="$PREFIX" \
        -DENABLE_LIBRARY=OFF \
        "$SOURCE_ROOT/fcitx-qt5-$FCITX_VERSION"
    make -j"$JOBS"
    make install
fi

qt_prefix_ready || die "Qt $QT_VERSION installation is incomplete: $PREFIX"
echo "==> Qt $QT_VERSION ready at $PREFIX"
