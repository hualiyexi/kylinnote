#!/usr/bin/env bash
# Build the bundled Linux package in Ubuntu 16.04 (glibc 2.23, GCC 5) so it
# runs on early Kylin V10 desktops whose userspace predates glibc 2.31.
# The bundle carries Qt 5.12.8 (built from source) and the fcitx input plugin.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
export DEBIAN_FRONTEND=noninteractive
PACKAGE_ARCH="$(dpkg --print-architecture)"
case "$PACKAGE_ARCH:$(uname -m)" in
    arm64:aarch64|amd64:x86_64) ;;
    *) echo "Unsupported CI architecture: $PACKAGE_ARCH / $(uname -m)" >&2; exit 1;;
esac

CMAKE_VERSION="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9][0-9A-Za-z.+~-]*).*/\1/p' CMakeLists.txt | head -n1)"
[[ -n "$CMAKE_VERSION" ]] || { echo 'ERROR: cannot read the project version from CMakeLists.txt' >&2; exit 1; }
if [[ -n "${KYLINLIST_EXPECT_VERSION:-}" && "$KYLINLIST_EXPECT_VERSION" != "$CMAKE_VERSION" ]]; then
    echo "ERROR: KYLINLIST_EXPECT_VERSION=$KYLINLIST_EXPECT_VERSION does not match the CMake project version $CMAKE_VERSION" >&2
    exit 1
fi

bash packaging/prepare-ci-apt.sh
apt-get install -y --no-install-recommends \
    build-essential binutils file dpkg-dev ca-certificates curl xz-utils \
    pkg-config perl \
    libx11-dev libxext-dev libxrender-dev libxi-dev libxfixes-dev libx11-xcb-dev \
    libxcb1-dev libxcb-glx0-dev libxcb-icccm4-dev libxcb-image0-dev \
    libxcb-keysyms1-dev libxcb-randr0-dev libxcb-render-util0-dev \
    libxcb-render0-dev libxcb-shape0-dev libxcb-shm0-dev libxcb-sync-dev \
    libxcb-xfixes0-dev libxcb-xinerama0-dev libxcb-xkb-dev \
    libxkbcommon-dev libxkbcommon-x11-dev \
    libfontconfig1-dev libfreetype6-dev libharfbuzz-dev libglib2.0-dev \
    libdbus-1-dev libsqlite3-dev libssl-dev libicu-dev zlib1g-dev \
    libpng12-dev libjpeg-dev extra-cmake-modules tzdata \
    fonts-dejavu-core fonts-wqy-microhei

# CMake 3.19.8 is the oldest upstream release that still publishes both
# x86_64 and aarch64 Linux binaries and satisfies CMakeLists.txt's 3.16 floor.
CMAKE_TOOL=3.19.8
case "$PACKAGE_ARCH" in
    amd64) CMAKE_ARCH=x86_64; CMAKE_SHA256=db0d7d225150dd6e08ce54995e671f9b4801b8e93e22df1eef52339f6bbbecd9;;
    arm64) CMAKE_ARCH=aarch64; CMAKE_SHA256=807f5afb2a560e00af9640e496d5673afefc2888bf0ed076412884a5ebb547a1;;
esac
LEGACY_CACHE="$PWD/build-qt-legacy"
CMAKE_DIR="$LEGACY_CACHE/cmake-$CMAKE_TOOL"
if [[ ! -x "$CMAKE_DIR/bin/cmake" ]]; then
    mkdir -p -- "$LEGACY_CACHE"
    CMAKE_ARCHIVE="$LEGACY_CACHE/cmake-$CMAKE_TOOL-Linux-$CMAKE_ARCH.tar.gz"
    curl --fail --location --retry 5 --retry-delay 2 --connect-timeout 20 \
        --silent --show-error \
        -o "$CMAKE_ARCHIVE.part" \
        "https://github.com/Kitware/CMake/releases/download/v$CMAKE_TOOL/cmake-$CMAKE_TOOL-Linux-$CMAKE_ARCH.tar.gz"
    printf '%s  %s\n' "$CMAKE_SHA256" "$CMAKE_ARCHIVE.part" | sha256sum -c -
    mv -f -- "$CMAKE_ARCHIVE.part" "$CMAKE_ARCHIVE"
    tar -xzf "$CMAKE_ARCHIVE" -C "$LEGACY_CACHE"
    mv -f -- "$LEGACY_CACHE/cmake-$CMAKE_TOOL-Linux-$CMAKE_ARCH" "$CMAKE_DIR"
fi
export PATH="$CMAKE_DIR/bin:$PATH"

QT_PREFIX="$LEGACY_CACHE/qt-5.12.8"
bash packaging/build-legacy-qt.sh --prefix "$QT_PREFIX" \
    --work-dir "${KYLINLIST_QT_WORK_DIR:-/tmp/build-legacy-qt-5.12.8}"

mkdir -p dist
bash packaging/build-deb.sh --arch "$PACKAGE_ARCH" --version "$CMAKE_VERSION" --bundle-qt \
    --qt-prefix "$QT_PREFIX" \
    --build-dir "$PWD/build-deb-$PACKAGE_ARCH-bundle" \
    --output-dir "$PWD/dist"
QMAKE="$QT_PREFIX/bin/qmake" bash packaging/user-installer/build.sh \
    "$PWD/dist/kylinlist_${CMAKE_VERSION}_${PACKAGE_ARCH}_bundle.deb" "$PWD/dist"
find dist -maxdepth 1 -name '*.deb' -exec ls -lh {} \;

if [[ -n "${HOST_UID:-}" && -n "${HOST_GID:-}" ]]; then
    chown -R "$HOST_UID:$HOST_GID" "$LEGACY_CACHE" 2>/dev/null || true
fi
