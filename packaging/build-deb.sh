#!/usr/bin/env bash
# Build the single Linux system-Qt package. CI builds this in Ubuntu 16.04
# (Xenial) against the distribution's Qt 5.5.1 for maximum compatibility across
# old and new Kylin desktops. --arch verifies the native host and package ELF
# architecture; it is not a cross-compilation switch.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"
ARCH=""
VERSION=""
QMAKE="${QMAKE:-}"
BUILD_DIR=""
OUTPUT_DIR=""
INSTALL_PREFIX="/usr"
DO_STRIP=yes
USE_SHLIBDEPS=no
JOBS="${CMAKE_BUILD_PARALLEL_LEVEL:-}"
EXPECTED_QT_VERSION="5.5.1"

usage() {
    printf '%s\n' \
        'Usage: bash packaging/build-deb.sh [--arch arm64|amd64]' \
        '       [--version VERSION] [--qmake FILE] [--build-dir DIR]' \
        '       [--output-dir DIR] [--prefix /usr] [--jobs N]' \
        '       [--no-strip] [--shlibdeps]' \
        'Builds an xz-compressed system-Qt .deb and a .deb.sha256 file without overwriting either.'
}
die() { echo "ERROR: $*" >&2; exit 1; }
while (($#)); do
    case "$1" in
        --arch|--version|--qmake|--build-dir|--output-dir|--prefix|--jobs)
            (($# >= 2)) || die "$1 requires a value"
            [[ -n "$2" ]] || die "$1 requires a nonempty value"
            case "$1" in
                --arch) ARCH="$2";;
                --version) VERSION="$2";;
                --qmake) QMAKE="$2";;
                --build-dir) BUILD_DIR="$2";;
                --output-dir) OUTPUT_DIR="$2";;
                --prefix) INSTALL_PREFIX="$2";;
                --jobs) JOBS="$2";;
            esac
            shift 2;;
        --no-strip) DO_STRIP=no; shift;;
        --shlibdeps) USE_SHLIBDEPS=yes; shift;;
        -h|--help) usage; exit 0;;
        *) die "Unknown argument: $1";;
    esac
done

for tool in cmake ctest dpkg dpkg-deb sha256sum readelf ldd; do
    command -v "$tool" >/dev/null || die "Missing tool: $tool"
done
[[ "$DO_STRIP" == no ]] || command -v strip >/dev/null || die 'Missing tool: strip'
NATIVE_ARCH="$(dpkg --print-architecture)"
ARCH="${ARCH:-$NATIVE_ARCH}"
[[ "$ARCH" == "$NATIVE_ARCH" ]] || die "--arch=$ARCH does not match this native build host ($NATIVE_ARCH)"
case "$ARCH:$(uname -m)" in
    arm64:aarch64) ELF_MACHINE='AArch64';;
    amd64:x86_64) ELF_MACHINE='Advanced Micro Devices X86-64';;
    *) die "Unsupported native architecture: $ARCH / $(uname -m)";;
esac
[[ "$INSTALL_PREFIX" == /usr ]] || die 'Debian packages require --prefix /usr'
if [[ -z "$JOBS" ]]; then
    command -v nproc >/dev/null || die 'Missing tool: nproc (or specify --jobs)'
    JOBS="$(nproc)"
fi
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || die '--jobs must be a positive integer'
# CMakeLists.txt is the single version source. Without --version the package
# always uses it; an explicit --version that differs is only a local experiment
# (the version is part of the artifact name) and can never enter the stable
# update channel, because generate-update-manifest.py only accepts the strict
# CMake X.Y.Z version.
CMAKE_VERSION="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9][0-9A-Za-z.+~-]*).*/\1/p' "$PROJECT_DIR/CMakeLists.txt" | head -n1)"
[[ -n "$CMAKE_VERSION" ]] || die 'No VERSION found in CMakeLists.txt'
if [[ -z "$VERSION" ]]; then
    VERSION="$CMAKE_VERSION"
fi
[[ "$VERSION" =~ ^[0-9][0-9A-Za-z.+~-]*$ ]] || die 'Invalid --version value'
if [[ "$VERSION" != "$CMAKE_VERSION" ]]; then
    echo "WARNING: package version $VERSION differs from the CMake project version $CMAKE_VERSION;" \
        "this experiment package is not eligible for the stable update channel" >&2
fi

if [[ -z "$QMAKE" ]]; then
    QMAKE=qmake
fi
if [[ -z "${QT_SELECT:-}" ]]; then export QT_SELECT=qt5; fi
QMAKE="$(command -v -- "$QMAKE" || true)"
[[ -n "$QMAKE" && -x "$QMAKE" ]] || die 'qmake is required (install Qt 5.5.1 development files)'
QT_VERSION="$("$QMAKE" -query QT_VERSION)"
[[ "$QT_VERSION" == "$EXPECTED_QT_VERSION" ]] \
    || die "Linux packages must be built with distro Qt $EXPECTED_QT_VERSION (Ubuntu 16.04 Xenial); found $QT_VERSION"
QT_PREFIX="$("$QMAKE" -query QT_INSTALL_PREFIX)"

MODE=system
# Installation identity written to <prefix>/share/kylinmemo/install-info.json.
# The variant string stays system-qt for update-channel compatibility.
case "$ARCH" in
    arm64) INFO_ARCH=arm64;;
    amd64) INFO_ARCH=amd64;;
    *) die "Unsupported install-info architecture: $ARCH";;
esac
INFO_VARIANT=system-qt
PKG_NAME="kylinmemo_${VERSION}_${ARCH}"
OUTPUT_DIR="${OUTPUT_DIR:-$PROJECT_DIR}"
mkdir -p -- "$OUTPUT_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd -P)"
OUTPUT="$OUTPUT_DIR/$PKG_NAME.deb"
OUTPUT_HASH="$OUTPUT.sha256"
[[ ! -e "$OUTPUT" && ! -L "$OUTPUT" && ! -e "$OUTPUT_HASH" && ! -L "$OUTPUT_HASH" ]] \
    || die "Refusing to overwrite package or checksum: $OUTPUT / $OUTPUT_HASH"
BUILD_DIR="${BUILD_DIR:-$PROJECT_DIR/build-deb-$ARCH-system}"
mkdir -p -- "$BUILD_DIR"
BUILD_DIR="$(cd "$BUILD_DIR" && pwd -P)"
PROJECT_REAL="$(cd "$PROJECT_DIR" && pwd -P)"
[[ "$BUILD_DIR" != / && "$BUILD_DIR" != "$PROJECT_REAL" ]] || die 'Use a separate build directory'
TEST_ENV=""
STAGING_ROOT=""
OUTPUT_TMP=""
cleanup() {
    [[ -z "$TEST_ENV" ]] || rm -rf -- "$TEST_ENV"
    [[ -z "$STAGING_ROOT" ]] || rm -rf -- "$STAGING_ROOT"
    [[ -z "$OUTPUT_TMP" ]] || rm -rf -- "$OUTPUT_TMP"
}
trap cleanup EXIT

CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX="$INSTALL_PREFIX"
    -DBUILD_TESTING=ON -DKYLINMEMO_WITH_DBUS=ON -DKYLINMEMO_REQUIRE_X11=ON
    -DCMAKE_PREFIX_PATH="$QT_PREFIX")
echo "==> Configure $VERSION / $ARCH / $MODE / Qt $QT_VERSION"
(
    cd "$BUILD_DIR"
    cmake "$PROJECT_DIR" "${CMAKE_ARGS[@]}"
)
cmake --build "$BUILD_DIR" -- -j"$JOBS"

# Even direct builds must not let Qt tests touch a real user's settings/bus.
TEST_ENV="$(mktemp -d "$BUILD_DIR/.test-env.XXXXXXXX")"
mkdir -m 0700 "$TEST_ENV/home" "$TEST_ENV/config" "$TEST_ENV/data" "$TEST_ENV/cache" \
    "$TEST_ENV/state" "$TEST_ENV/runtime" "$TEST_ENV/tmp"
(
    export HOME="$TEST_ENV/home" XDG_CONFIG_HOME="$TEST_ENV/config" XDG_DATA_HOME="$TEST_ENV/data"
    export XDG_CACHE_HOME="$TEST_ENV/cache" XDG_STATE_HOME="$TEST_ENV/state" XDG_RUNTIME_DIR="$TEST_ENV/runtime"
    export XDG_CONFIG_DIRS=/etc/xdg XDG_DATA_DIRS=/usr/local/share:/usr/share
    export TMPDIR="$TEST_ENV/tmp" TMP="$TEST_ENV/tmp" TEMP="$TEST_ENV/tmp"
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$TEST_ENV/no-session-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$TEST_ENV/no-system-bus"
    unset DBUS_STARTER_ADDRESS DBUS_STARTER_BUS_TYPE DBUS_SESSION_BUS_PID XAUTHORITY KYLINMEMO_DATA_DIR
    for test in tasks ui; do
        test_list="$(cmake -E chdir "$BUILD_DIR" ctest -C Release -N -R "^${test}$")"
        printf '%s\n' "$test_list"
        printf '%s\n' "$test_list" | grep -Eq '^[[:space:]]*Total Tests:[[:space:]]+1[[:space:]]*$' \
            || die "Required CTest suite is missing or duplicated: $test"
    done
    cmake -E chdir "$BUILD_DIR" ctest -C Release --output-on-failure
)

# Never delete a pre-existing staging path: an intermediate symlink could lead
# outside the build tree. Use only a new private directory created by this run.
STAGING_ROOT="$(mktemp -d "$BUILD_DIR/.staging.XXXXXXXX")"
STAGING="$STAGING_ROOT/$PKG_NAME"
mkdir -p "$STAGING/DEBIAN"
DESTDIR="$STAGING" cmake --build "$BUILD_DIR" --target install

# hicolor PNG 多尺寸图标：部分麒麟 UKUI 菜单/桌面在未装 qsvgicon 时只认位图图标。
# CMake 安装同一母版的 scalable/apps/kylinmemo.svg；这里补齐同母版的 PNG 尺寸组。
# 这 8 个尺寸是当前自有品牌的固定集，缺失任何一个都不能静默跳过。
HICOLOR_SIZES=(16 22 24 32 48 64 128 256)
HICOLOR_SRC="$PROJECT_DIR/src/resources/icons/hicolor"
[[ -d "$HICOLOR_SRC" ]] || die "Required hicolor icon source directory is missing: $HICOLOR_SRC"
for size in "${HICOLOR_SIZES[@]}"; do
    png_src="$HICOLOR_SRC/${size}x${size}/apps/kylinmemo.png"
    [[ -s "$png_src" ]] || die "Required hicolor PNG icon missing or empty: $png_src"
    install -D -m 0644 "$png_src" \
        "$STAGING$INSTALL_PREFIX/share/icons/hicolor/${size}x${size}/apps/kylinmemo.png"
done
for size in "${HICOLOR_SIZES[@]}"; do
    [[ -s "$STAGING$INSTALL_PREFIX/share/icons/hicolor/${size}x${size}/apps/kylinmemo.png" ]] \
        || die "Staged hicolor PNG icon missing or empty: ${size}x${size}"
done

# CMake installs the updater helper beside the data directory so a user-level
# bundle derived from this deb carries the same standalone helper.
UPDATER="$STAGING$INSTALL_PREFIX/lib/kylinmemo/kylinmemo-updater"
[[ -x "$UPDATER" ]] || die "CMake install did not provide the updater helper: $UPDATER"

# Machine-readable installation identity consumed by the in-app updater
# (client lookup path on Linux: /usr[/local]/share/kylinmemo/install-info.json).
INFO_SHARE_DIR="$STAGING$INSTALL_PREFIX/share/kylinmemo"
mkdir -p -- "$INFO_SHARE_DIR"
printf '{"product": "kylinmemo", "platform": "linux", "version": "%s", "arch": "%s", "variant": "%s"}\n' \
    "$VERSION" "$INFO_ARCH" "$INFO_VARIANT" > "$INFO_SHARE_DIR/install-info.json"

sed "s/^Version:.*/Version: $VERSION/; s/^Architecture:.*/Architecture: $ARCH/" \
    "$SCRIPT_DIR/deb/DEBIAN/control" > "$STAGING/DEBIAN/control"
install -m 0755 "$SCRIPT_DIR/deb/DEBIAN/postinst" "$STAGING/DEBIAN/postinst"
install -m 0755 "$SCRIPT_DIR/deb/DEBIAN/prerm" "$STAGING/DEBIAN/prerm"

verify_architecture() {
    local elf="$1" machine
    readelf -h "$elf" >/dev/null 2>&1 || die "Not an ELF file: $elf"
    machine="$(LC_ALL=C readelf -h "$elf" | sed -n 's/^[[:space:]]*Machine:[[:space:]]*//p')"
    [[ "$machine" == "$ELF_MACHINE" ]] || die "ELF architecture mismatch: $elf ($machine, wanted $ELF_MACHINE)"
}
needed_libraries() {
    LC_ALL=C readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p'
}
max_glibc_requirement() {
    local elf glibc versions=""
    while IFS= read -r -d '' elf; do
        readelf -h "$elf" >/dev/null 2>&1 || continue
        glibc="$(LC_ALL=C readelf --version-info "$elf" 2>/dev/null \
            | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)*' | sed 's/^GLIBC_//' || true)"
        [[ -z "$glibc" ]] || versions+="$glibc"$'\n'
    done < <(find "$@" -type f -print0)
    printf '%s' "$versions" | sort -Vu | tail -n1
}
max_glibcxx_requirement() {
    local elf glibcxx versions=""
    while IFS= read -r -d '' elf; do
        readelf -h "$elf" >/dev/null 2>&1 || continue
        glibcxx="$(LC_ALL=C readelf --version-info "$elf" 2>/dev/null \
            | grep -oE 'GLIBCXX_[0-9]+(\.[0-9]+)*' | sed 's/^GLIBCXX_//' || true)"
        [[ -z "$glibcxx" ]] || versions+="$glibcxx"$'\n'
    done < <(find "$@" -type f -print0)
    printf '%s' "$versions" | sort -Vu | tail -n1
}

BIN="$STAGING$INSTALL_PREFIX/bin/kylinmemo"
[[ -x "$BIN" ]] || die "Installed executable missing: $BIN"
verify_architecture "$BIN"
[[ -x "$UPDATER" ]] || die "Updater helper is not executable: $UPDATER"
verify_architecture "$UPDATER"

# This package uses the target system's Qt. It must never carry Qt libraries
# or plugins (the self-contained bundle has been retired).
if find "$STAGING$INSTALL_PREFIX" \( -name 'libQt5*.so*' -o -path '*/plugins/*' \) -print -quit | grep -q .; then
    die 'System-Qt package unexpectedly contains bundled Qt libraries or plugins'
fi
if [[ -e "$STAGING$INSTALL_PREFIX/lib/kylinmemo/kylinmemo" ]]; then
    die 'System-Qt package must install the executable at /usr/bin/kylinmemo'
fi

for elf in "$BIN" "$UPDATER"; do
    while IFS= read -r need; do
        [[ -n "$need" ]] || continue
        if [[ "$need" == libQt5* ]]; then
            resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$elf" | awk -v need="$need" '$1 == need && $2 == "=>" {print $3}')"
            [[ -n "$resolved" && -f "$resolved" ]] || die "Qt dependency did not resolve on the build host: $need from $elf"
            [[ "$resolved" != "$STAGING"* ]] || die "Qt dependency resolved inside staging: $need from $elf"
        fi
    done < <(needed_libraries "$elf")
done
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$BIN")" || die "ldd failed: $BIN"
[[ "$resolved" != *'not found'* ]] || die "Unresolved dependency on the build host: $BIN"$'\n'"$resolved"
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$UPDATER")" || die "ldd failed: $UPDATER"
[[ "$resolved" != *'not found'* ]] || die "Unresolved dependency on the build host: $UPDATER"$'\n'"$resolved"

REQUIRED_GLIBC="$(max_glibc_requirement "$STAGING$INSTALL_PREFIX")"
[[ -n "$REQUIRED_GLIBC" ]] || die 'Cannot determine required glibc version'
REQUIRED_GLIBCXX="$(max_glibcxx_requirement "$STAGING$INSTALL_PREFIX")"
if [[ -n "$REQUIRED_GLIBCXX" ]]; then
    # GCC 5 / libstdc++ 5.1 provides GLIBCXX_3.4.21; a higher floor would
    # silently drop support for Ubuntu 16.04-era target desktops.
    max_abi="$(printf '%s\n%s\n' '3.4.21' "$REQUIRED_GLIBCXX" | sort -V | tail -n1)"
    [[ "$max_abi" == '3.4.21' ]] \
        || die "Package requires GLIBCXX_$REQUIRED_GLIBCXX, newer than GCC 5.1 / libstdc++ 5.1"
fi
QT_DEPENDS="libqt5core5a (>= $QT_VERSION), libqt5gui5 (>= $QT_VERSION), libqt5widgets5 (>= $QT_VERSION), libqt5sql5 (>= $QT_VERSION), libqt5network5 (>= $QT_VERSION), libqt5dbus5 (>= $QT_VERSION), libqt5sql5-sqlite (>= $QT_VERSION), libqt5svg5 (>= $QT_VERSION)"
DEPENDS="libc6 (>= $REQUIRED_GLIBC), libstdc++6 (>= 5.1), libgcc-s1 | libgcc1, libx11-6, tzdata, $QT_DEPENDS"
if [[ "$USE_SHLIBDEPS" == yes ]]; then
    command -v dpkg-shlibdeps >/dev/null || die 'Install dpkg-dev for --shlibdeps'
    # dpkg-shlibdeps expects debian/control in its working directory. Keep
    # this generated file inside our new private staging root, not a reused
    # build directory where it could overwrite an existing file or symlink.
    mkdir -m 0700 "$STAGING_ROOT/debian"
    printf 'Source: kylinmemo\nSection: utils\nPriority: optional\nMaintainer: KylinMemo <kylinmemo@localhost>\n\nPackage: kylinmemo\nArchitecture: any\nDescription: Local tasks and checklists\n' > "$STAGING_ROOT/debian/control"
    DEPS="$(cd "$STAGING_ROOT" && dpkg-shlibdeps -O -e"$BIN" -e"$UPDATER")" || die 'dpkg-shlibdeps failed'
    [[ "$DEPS" == shlibs:Depends=* && -n "${DEPS#shlibs:Depends=}" ]] || die 'dpkg-shlibdeps returned no dependencies'
    DEPS="${DEPS#shlibs:Depends=}"
    DEPS="$(printf '%s\n' "$DEPS" | sed -E 's/libgcc-s1( \([^)]*\))?/libgcc-s1 | libgcc1/g')"
    DEPENDS="$DEPS, tzdata, $QT_DEPENDS"
fi
if [[ "$DO_STRIP" == yes ]]; then
    strip --strip-unneeded "$BIN" "$UPDATER"
fi
sed -i "s/^Depends:.*/Depends: $DEPENDS/" "$STAGING/DEBIAN/control"
INSTALLED_SIZE="$(du -sk "$STAGING$INSTALL_PREFIX" | cut -f1)"
printf 'Installed-Size: %s\n' "$INSTALLED_SIZE" >> "$STAGING/DEBIAN/control"
# Build and verify privately on the output filesystem, then publish with hard
# links so neither a concurrent build nor an existing artifact is overwritten.
export TMPDIR="$TEST_ENV/tmp"
OUTPUT_TMP="$(mktemp -d "$OUTPUT_DIR/.${PKG_NAME}.XXXXXXXX")"
TEMP_PACKAGE="$OUTPUT_TMP/$PKG_NAME.deb"
# dpkg 1.18 (Ubuntu 16.04) predates --root-owner-group, but the legacy build
# container is root and all staged files are already owned by root.
DPKG_DEB_ARGS=(-Zxz --build)
if dpkg-deb --help 2>&1 | grep -q -- '--root-owner-group'; then
    DPKG_DEB_ARGS+=(--root-owner-group)
fi
dpkg-deb "${DPKG_DEB_ARGS[@]}" "$STAGING" "$TEMP_PACKAGE"
[[ "$(dpkg-deb -f "$TEMP_PACKAGE" Package)" == kylinmemo ]] || die 'Package name mismatch'
[[ "$(dpkg-deb -f "$TEMP_PACKAGE" Architecture)" == "$ARCH" ]] || die 'Package architecture mismatch'
[[ "$(dpkg-deb -f "$TEMP_PACKAGE" Version)" == "$VERSION" ]] || die 'Package version mismatch'
PACKAGE_DEPENDS="$(dpkg-deb -f "$TEMP_PACKAGE" Depends)"
for required in libc6 libstdc++6 libx11-6 tzdata libqt5core5a libqt5gui5 \
                libqt5widgets5 libqt5sql5 libqt5network5 libqt5dbus5 \
                libqt5sql5-sqlite libqt5svg5; do
    found=no
    while IFS= read -r dependency; do
        dependency="$(printf '%s\n' "$dependency" \
            | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//; s/[[:space:]]*\([^)]*\)//g; s/[[:space:]]+$//')"
        [[ "$dependency" == "$required" ]] && { found=yes; break; }
    done < <(printf '%s\n' "$PACKAGE_DEPENDS" | tr ',' '\n')
    [[ "$found" == yes ]] || die "Packaged Depends is missing $required"
done
PACKAGE_LISTING="$(dpkg-deb -c "$TEMP_PACKAGE")"
printf '%s\n' "$PACKAGE_LISTING" | grep -Fq './usr/bin/kylinmemo' \
    || die 'Package is missing /usr/bin/kylinmemo'
printf '%s\n' "$PACKAGE_LISTING" | grep -Fq './usr/lib/kylinmemo/kylinmemo-updater' \
    || die 'Package is missing /usr/lib/kylinmemo/kylinmemo-updater'
if printf '%s\n' "$PACKAGE_LISTING" | grep -Eq '(^|[[:space:]])(\./)?usr/lib/.*(libQt5[^/]*\.so|/plugins/)'; then
    die 'Package mysteriously contains bundled Qt libraries or plugins'
fi
INFO_CHECK_ROOT="$(mktemp -d "$TEST_ENV/tmp/.install-info.XXXXXXXX")"
dpkg-deb -x "$TEMP_PACKAGE" "$INFO_CHECK_ROOT"
INFO_CHECK_FILE="$INFO_CHECK_ROOT$INSTALL_PREFIX/share/kylinmemo/install-info.json"
[[ -f "$INFO_CHECK_FILE" ]] || die 'install-info.json is missing inside the built package'
INFO_EXPECTED="$TEST_ENV/tmp/expected-install-info.json"
printf '{"product": "kylinmemo", "platform": "linux", "version": "%s", "arch": "%s", "variant": "%s"}\n' \
    "$VERSION" "$INFO_ARCH" "$INFO_VARIANT" > "$INFO_EXPECTED"
cmp -s "$INFO_CHECK_FILE" "$INFO_EXPECTED" \
    || die "Packaged install-info.json mismatch: $(<"$INFO_CHECK_FILE")"
(cd "$OUTPUT_TMP" && sha256sum "$PKG_NAME.deb" > "$PKG_NAME.deb.sha256")
dpkg-deb --info "$TEMP_PACKAGE"
ln -T -- "$TEMP_PACKAGE" "$OUTPUT" || die "Cannot publish package without overwriting: $OUTPUT"
if ! ln -T -- "$OUTPUT_TMP/$PKG_NAME.deb.sha256" "$OUTPUT_HASH"; then
    [[ ! "$TEMP_PACKAGE" -ef "$OUTPUT" ]] || rm -- "$OUTPUT"
    die "Cannot publish checksum without overwriting: $OUTPUT_HASH"
fi
printf '==> Built %s\n==> SHA-256: %s\n' "$OUTPUT" "$(<"$OUTPUT_HASH")"
