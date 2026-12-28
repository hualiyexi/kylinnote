#!/usr/bin/env bash
# Build the single Linux package in Ubuntu 16.04 (Xenial) against the distro
# Qt 5.5.1. The resulting system-Qt .deb is compatible with both early Kylin /
# Xenial userspaces and newer Focal / Kylin desktops. The user-level archive is
# derived from that same .deb, carrying no bundled Qt libraries or plugins.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
export DEBIAN_FRONTEND=noninteractive
export QT_SELECT=qt5
PACKAGE_ARCH="$(dpkg --print-architecture)"
case "$PACKAGE_ARCH:$(uname -m)" in
    arm64:aarch64|amd64:x86_64) ;;
    *) echo "Unsupported CI architecture: $PACKAGE_ARCH / $(uname -m)" >&2; exit 1;;
esac

# The package must stay on the oldest supported userspace: Ubuntu 16.04 / glibc
# 2.23 with its distro Qt 5.5.1. Building on a newer host would silently raise
# C++/Qt/glibc runtime requirements.
[[ -r /etc/os-release ]] || { echo 'ERROR: Cannot read /etc/os-release' >&2; exit 1; }
# shellcheck disable=SC1091
. /etc/os-release
[[ "${ID:-}" == ubuntu && "${VERSION_ID:-}" == 16.04 ]] \
    || { echo "ERROR: Linux packages must be built on Ubuntu 16.04 (found ${PRETTY_NAME:-unknown})" >&2; exit 1; }
GLIBC_VERSION="$(ldd --version | sed -n '1s/.* \([0-9][0-9.]*\)$/\1/p')"
[[ "$GLIBC_VERSION" == 2.23 ]] || { echo "ERROR: Xenial build requires glibc 2.23 (found $GLIBC_VERSION)" >&2; exit 1; }

# The expected release version is passed through the KYLINMEMO_EXPECT_VERSION
# environment variable (chosen over a positional argument so CI can forward it
# through `docker run -e` without changing the call below). CI packages are
# never version experiments: it must equal the CMake project version.
CMAKE_VERSION="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9][0-9A-Za-z.+~-]*).*/\1/p' CMakeLists.txt | head -n1)"
[[ -n "$CMAKE_VERSION" ]] || { echo 'ERROR: cannot read the project version from CMakeLists.txt' >&2; exit 1; }
if [[ -n "${KYLINMEMO_EXPECT_VERSION:-}" && "$KYLINMEMO_EXPECT_VERSION" != "$CMAKE_VERSION" ]]; then
    echo "ERROR: KYLINMEMO_EXPECT_VERSION=$KYLINMEMO_EXPECT_VERSION does not match the CMake project version $CMAKE_VERSION" >&2
    exit 1
fi

bash packaging/prepare-ci-apt.sh
apt-get install -y --no-install-recommends \
    build-essential binutils file dpkg-dev ca-certificates cmake \
    qtbase5-dev qtbase5-dev-tools qt5-qmake qt5-default \
    libqt5sql5-sqlite libqt5svg5 libqt5svg5-dev \
    libx11-dev libxext-dev libxrender-dev libxi-dev libgl1-mesa-dev \
    libxcb-xinerama0 libxkbcommon-x11-0 \
    fonts-dejavu-core fonts-wqy-microhei tzdata

QT_VERSION="$(qmake -query QT_VERSION)"
[[ "$QT_VERSION" == 5.5.1 ]] \
    || { echo "ERROR: Xenial distro Qt 5.5.1 is required; found $QT_VERSION" >&2; exit 1; }
cmake --version | sed -n '1p'

# Each build has its own cache/staging tree and writes directly to dist.
mkdir -p dist
bash packaging/build-deb.sh --arch "$PACKAGE_ARCH" --version "$CMAKE_VERSION" \
    --build-dir "$PWD/build-deb-$PACKAGE_ARCH-system" --output-dir "$PWD/dist"
DEB="$PWD/dist/kylinmemo_${CMAKE_VERSION}_${PACKAGE_ARCH}.deb"
bash packaging/user-installer/build.sh "$DEB" "$PWD/dist"
find dist -maxdepth 1 \( -name '*.deb' -o -name '*_user-bundle.tar.gz' \) -exec ls -lh {} \;

if [[ -n "${HOST_UID:-}" && -n "${HOST_GID:-}" ]]; then
    for output in \
        "$DEB" "$DEB.sha256" \
        "$PWD/dist/kylinmemo_${CMAKE_VERSION}_${PACKAGE_ARCH}_user-bundle.tar.gz" \
        "$PWD/dist/kylinmemo_${CMAKE_VERSION}_${PACKAGE_ARCH}_user-bundle.tar.gz.sha256"; do
        [[ -e "$output" ]] && chown "$HOST_UID:$HOST_GID" "$output" 2>/dev/null || true
    done
    [[ -d "$PWD/build-deb-$PACKAGE_ARCH-system" ]] \
        && chown -R "$HOST_UID:$HOST_GID" "$PWD/build-deb-$PACKAGE_ARCH-system" 2>/dev/null || true
fi
