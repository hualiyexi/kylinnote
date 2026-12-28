#!/usr/bin/env bash
# Offline runtime validation for the single system-Qt package on both Ubuntu
# 16.04 (Xenial, Qt 5.5.1) and Ubuntu 20.04 (Focal, Qt 5.12.8).
#
# Phase 1 (disposable base container, network/apt allowed; runtime packages only):
#   bash packaging/test-runtime.sh --prepare FILE.deb
# Phase 2 (committed image, `--network none`, no build tools):
#   bash packaging/test-runtime.sh --verify FILE.deb
#
# --prepare installs only the deb's declared runtime Depends plus runtime test
# tools (Xvfb, D-Bus, fonts, binutils). It never installs compilers, CMake,
# qmake or Qt development packages.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE=""
DEB=""
INSPECT_DIR=""
VERIFY_TMP=""

usage() {
    printf '%s\n' \
        'Usage: test-runtime.sh --prepare FILE.deb' \
        '       test-runtime.sh --verify FILE.deb' \
        '       test-runtime.sh FILE.deb          (same as --verify)' \
        'Offline runtime checks for Ubuntu 16.04 (Xenial) and 20.04 (Focal).' \
        'Set KYLINMEMO_EXPECT_VERSION=X.Y.Z to also pin the package version.'
}
die() { echo "ERROR: $*" >&2; exit 1; }
cleanup() {
    [[ -z "$INSPECT_DIR" ]] || rm -rf -- "$INSPECT_DIR"
    [[ -z "$VERIFY_TMP" ]] || rm -rf -- "$VERIFY_TMP"
}
trap cleanup EXIT
while (($#)); do
    case "$1" in
        --prepare) [[ -z "$MODE" || "$MODE" == prepare ]] || die 'Choose only one of --prepare or --verify'; MODE=prepare; shift;;
        --verify) [[ -z "$MODE" || "$MODE" == verify ]] || die 'Choose only one of --prepare or --verify'; MODE=verify; shift;;
        -h|--help) usage; exit 0;;
        --*) die "Unknown argument: $1";;
        *) [[ -z "$DEB" ]] || die 'Pass exactly one deb'; DEB="$1"; shift;;
    esac
done
[[ -n "$MODE" ]] || MODE=verify
[[ -f "${DEB:-}" ]] || die 'An ordinary system-Qt .deb path is required'
[[ "$EUID" == 0 ]] || die 'Run inside a disposable root container'
[[ -r /etc/os-release ]] || die 'Cannot read /etc/os-release'
# shellcheck disable=SC1091
. /etc/os-release
case "${ID:-}:${VERSION_ID:-}" in
    ubuntu:16.04) DISTRO=xenial;;
    ubuntu:20.04) DISTRO=focal;;
    *) die "This runtime check supports Ubuntu 16.04 and 20.04 (found ${PRETTY_NAME:-unknown})";;
esac

NATIVE_ARCH="$(dpkg --print-architecture)"
case "$NATIVE_ARCH:$(uname -m)" in
    arm64:aarch64) ELF_MACHINE='AArch64'; INFO_ARCH=arm64;;
    amd64:x86_64) ELF_MACHINE='Advanced Micro Devices X86-64'; INFO_ARCH=amd64;;
    *) die "Unsupported native architecture: $NATIVE_ARCH / $(uname -m)";;
esac

PACKAGE_NAME="$(dpkg-deb -f "$DEB" Package)"
PACKAGE_VERSION="$(dpkg-deb -f "$DEB" Version)"
PACKAGE_ARCH="$(dpkg-deb -f "$DEB" Architecture)"
DEPENDS="$(dpkg-deb -f "$DEB" Depends)"
[[ "$PACKAGE_NAME" == kylinmemo ]] || die "Unexpected package name: $PACKAGE_NAME"
[[ "$PACKAGE_ARCH" == "$NATIVE_ARCH" ]] || die "Package architecture $PACKAGE_ARCH does not match host $NATIVE_ARCH"
[[ "$PACKAGE_VERSION" =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]] \
    || die "Package version is not a strict X.Y.Z release: $PACKAGE_VERSION"
if [[ -n "${KYLINMEMO_EXPECT_VERSION:-}" && "$PACKAGE_VERSION" != "$KYLINMEMO_EXPECT_VERSION" ]]; then
    die "Package version $PACKAGE_VERSION does not match KYLINMEMO_EXPECT_VERSION=$KYLINMEMO_EXPECT_VERSION"
fi
[[ -n "$DEPENDS" ]] || die 'Package has no Depends field'

depends_has_package() {
    local wanted="$1" group alternative name
    while IFS= read -r group; do
        [[ -n "${group//[[:space:]]/}" ]] || continue
        IFS='|' read -r -a alternatives <<< "$group"
        for alternative in "${alternatives[@]}"; do
            name="$(printf '%s\n' "$alternative" \
                | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//; s/[[:space:]]*\([^)]*\)//g; s/[[:space:]]+$//')"
            [[ "$name" == "$wanted" ]] && return 0
        done
    done < <(printf '%s\n' "$DEPENDS" | tr ',' '\n')
    return 1
}
for required in libc6 libstdc++6 libx11-6 tzdata libqt5core5a libqt5gui5 \
                libqt5widgets5 libqt5sql5 libqt5network5 libqt5dbus5 \
                libqt5sql5-sqlite libqt5svg5; do
    depends_has_package "$required" || die "Depends is missing required runtime package: $required"
done
depends_has_package libgcc-s1 || depends_has_package libgcc1 \
    || die 'Depends is missing libgcc-s1 | libgcc1'

LISTING="$(dpkg-deb -c "$DEB")"
PACKAGE_PATHS="$(printf '%s\n' "$LISTING" | awk '{print $NF}')"
for required in \
    ./usr/bin/kylinmemo \
    ./usr/lib/kylinmemo/kylinmemo-updater \
    ./usr/share/kylinmemo/install-info.json \
    ./usr/share/kylinmemo/web/index.html \
    ./usr/share/applications/KylinMemo.desktop \
    ./usr/share/icons/hicolor/scalable/apps/kylinmemo.svg; do
    grep -Fxq "$required" <<< "$PACKAGE_PATHS" || die "Package is missing $required"
done
# 旧版 UKUI 在没有 qsvgicon 时只认位图图标；自有品牌必须始终携带固定 8 尺寸 PNG。
HICOLOR_SIZES=(16 22 24 32 48 64 128 256)
for size in "${HICOLOR_SIZES[@]}"; do
    png_path="./usr/share/icons/hicolor/${size}x${size}/apps/kylinmemo.png"
    grep -Fxq "$png_path" <<< "$PACKAGE_PATHS" \
        || die "Package is missing required ${size}x${size} hicolor PNG icon"
done
while IFS= read -r entry; do
    case "$entry" in
        ''|./usr/lib/kylinmemo/|./usr/lib/kylinmemo/kylinmemo-updater) ;;
        *) die "Unexpected file under /usr/lib/kylinmemo in system-Qt package: $entry";;
    esac
done < <(printf '%s\n' "$PACKAGE_PATHS" | grep '^\./usr/lib/kylinmemo/' || true)
if printf '%s\n' "$PACKAGE_PATHS" | grep -Eq '(^|/)libQt5[^/]*\.so|(^|/)plugins/'; then
    die 'Package must use system Qt and carry no bundled Qt libraries or plugins'
fi

INSPECT_DIR="$(mktemp -d /tmp/kylinmemo-deb-info.XXXXXXXX)"
dpkg-deb -x "$DEB" "$INSPECT_DIR"
INFO="$INSPECT_DIR/usr/share/kylinmemo/install-info.json"
[[ -f "$INFO" ]] || die 'Package is missing install-info.json'
printf '{"product": "kylinmemo", "platform": "linux", "version": "%s", "arch": "%s", "variant": "system-qt"}\n' \
    "$PACKAGE_VERSION" "$INFO_ARCH" > "$INSPECT_DIR/expected-install-info.json"
cmp -s "$INFO" "$INSPECT_DIR/expected-install-info.json" \
    || die "install-info.json mismatch: $(<"$INFO")"

assert_runtime_only() {
    local pkg status
    if command -v qmake >/dev/null 2>&1 || command -v cmake >/dev/null 2>&1; then
        die 'Runtime image must not contain build tools such as qmake or cmake'
    fi
    for pkg in qtbase5-dev qtbase5-dev-tools qt5-qmake build-essential; do
        status="$(dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null || true)"
        [[ "$status" != 'install ok installed' ]] \
            || die "Runtime image must not contain build dependency: $pkg"
    done
}

if [[ "$MODE" == prepare ]]; then
    bash "$SCRIPT_DIR/prepare-ci-apt.sh"
    # Expand dependency groups; choose the first alternative this distribution
    # actually provides (Focal has libgcc-s1 while Xenial has libgcc1).
    BASE_PACKAGES=""
    while IFS= read -r group; do
        [[ -n "${group//[[:space:]]/}" ]] || continue
        IFS='|' read -r -a alternatives <<< "$group"
        chosen=""
        for alternative in "${alternatives[@]}"; do
            name="$(printf '%s\n' "$alternative" \
                | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//; s/[[:space:]]*\([^)]*\)//g; s/[[:space:]]+$//')"
            if apt-cache show "$name" >/dev/null 2>&1; then
                chosen="$name"
                break
            fi
        done
        [[ -n "$chosen" ]] || die "No available alternative in dependency group: $group"
        BASE_PACKAGES+="$chosen "
    done < <(printf '%s\n' "$DEPENDS" | tr ',' '\n')
    # Runtime-only test tools: no compilers, CMake, qmake or Qt headers.
    # shellcheck disable=SC2086
    apt-get install -y --no-install-recommends $BASE_PACKAGES \
        binutils file xvfb xauth dbus-x11 \
        fonts-dejavu-core fonts-wqy-microhei
    if apt-cache show fcitx-frontend-qt5 >/dev/null 2>&1; then
        if ! apt-get install -y --no-install-recommends fcitx-frontend-qt5; then
            echo 'WARNING: fcitx-frontend-qt5 unavailable; fcitx plugin smoke will be skipped' >&2
        fi
    else
        echo 'NOTE: fcitx-frontend-qt5 is not available on this distro; fcitx plugin smoke will be skipped'
    fi
    assert_runtime_only
    echo "==> Prepared $DISTRO runtime image with declared runtime dependencies only (no build deps)"
    exit 0
fi

assert_runtime_only
for tool in readelf ldd dpkg dpkg-deb dpkg-query xvfb-run dbus-run-session timeout sha256sum cmp; do
    command -v "$tool" >/dev/null || die "Missing runtime verification tool: $tool (run --prepare first)"
done

# Save the packaged default desktop entry before installation so we can prove
# the postinst branding override never modifies the package's own file.
cp -- "$INSPECT_DIR/usr/share/applications/KylinMemo.desktop" "$INSPECT_DIR/expected.desktop"

# Install branding configuration BEFORE dpkg -i: postinst must apply it
# headlessly via /usr/bin/kylinmemo --refresh-system-branding.
BRAND_DIR=/etc/kylinmemo/branding
[[ ! -e "$BRAND_DIR" && ! -L "$BRAND_DIR" ]] || die "Unexpected pre-existing $BRAND_DIR in clean runtime image"
mkdir -p -- "$BRAND_DIR"
printf '%s\n' '{"displayName":"KylinMemo CI Test Brand","logo":"logo.svg"}' > "$BRAND_DIR/branding.json"
cat > "$BRAND_DIR/logo.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><rect width="32" height="32" rx="6" fill="#ef7566"/></svg>
EOF

VERIFY_TMP="$(mktemp -d /tmp/kylinmemo-runtime.XXXXXXXX)"
mkdir -m 0700 "$VERIFY_TMP/home" "$VERIFY_TMP/config" "$VERIFY_TMP/data" \
    "$VERIFY_TMP/cache" "$VERIFY_TMP/state" "$VERIFY_TMP/runtime" "$VERIFY_TMP/tmp"
INSTALL_LOG="$VERIFY_TMP/install.log"
if ! env -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u DISPLAY \
    QT_DEBUG_PLUGINS=1 dpkg -i "$DEB" > "$INSTALL_LOG" 2>&1; then
    tail -n 120 "$INSTALL_LOG" >&2 || true
    die 'Offline dpkg -i failed'
fi
[[ "$(dpkg-query -W -f='${Status}' kylinmemo)" == 'install ok installed' ]] \
    || die 'Offline dpkg install did not leave kylinmemo installed and configured'
[[ "$(dpkg-query -W -f='${Version}' kylinmemo)" == "$PACKAGE_VERSION" ]] || die 'Installed package version mismatch'
[[ "$(dpkg-query -W -f='${Architecture}' kylinmemo)" == "$NATIVE_ARCH" ]] || die 'Installed package architecture mismatch'
AUDIT="$(dpkg --audit)"
[[ -z "$AUDIT" ]] || die "dpkg reports broken packages after offline install:"$'\n'"$AUDIT"

version_satisfies() {
    local actual="$1" op="$2" wanted="$3"
    case "$op" in
        '>=') dpkg --compare-versions "$actual" ge "$wanted";;
        '<=') dpkg --compare-versions "$actual" le "$wanted";;
        '='|'==') dpkg --compare-versions "$actual" eq "$wanted";;
        '>>') dpkg --compare-versions "$actual" gt "$wanted";;
        '<<') dpkg --compare-versions "$actual" lt "$wanted";;
        *) return 1;;
    esac
}
dependency_alternative_installed() {
    local alternative="$1" name constraint info status actual op wanted
    name="$(printf '%s\n' "$alternative" | sed -E 's/^[[:space:]]+//; s/[[:space:]]*\(.*$//; s/[[:space:]]+$//')"
    constraint="$(printf '%s\n' "$alternative" | sed -nE 's/^[^(]*\(([^)]*)\).*/\1/p')"
    info="$(dpkg-query -W -f='${Status}	${Version}' "$name" 2>/dev/null || true)"
    [[ "$info" == *$'\t'* ]] || return 1
    status="${info%%$'\t'*}"
    actual="${info#*$'\t'}"
    [[ "$status" == 'install ok installed' ]] || return 1
    if [[ -n "$constraint" ]]; then
        read -r op wanted <<< "$constraint"
        version_satisfies "$actual" "$op" "$wanted" || return 1
    fi
    return 0
}
while IFS= read -r group; do
    [[ -n "${group//[[:space:]]/}" ]] || continue
    satisfied=no
    while IFS= read -r alternative; do
        if dependency_alternative_installed "$alternative"; then
            satisfied=yes
            break
        fi
    done < <(printf '%s\n' "$group" | tr '|' '\n')
    [[ "$satisfied" == yes ]] || die "Declared dependency is not installed: $group"
done < <(printf '%s\n' "$DEPENDS" | tr ',' '\n')

BIN=/usr/bin/kylinmemo
UPDATER=/usr/lib/kylinmemo/kylinmemo-updater
[[ -x "$BIN" ]] || die 'Installed executable is missing or not executable'
[[ -x "$UPDATER" ]] || die 'Installed updater helper is missing or not executable'
[[ -s /usr/share/kylinmemo/install-info.json ]] || die 'Installed install-info.json is missing'
printf '{"product": "kylinmemo", "platform": "linux", "version": "%s", "arch": "%s", "variant": "system-qt"}\n' \
    "$PACKAGE_VERSION" "$INFO_ARCH" | cmp -s - /usr/share/kylinmemo/install-info.json \
    || die 'Installed install-info.json identity mismatch'
[[ -s /usr/share/kylinmemo/web/index.html ]] || die 'Installed WebUI assets are missing'
if find /usr/lib/kylinmemo \( -name 'libQt5*.so*' -o -name 'plugins' \) -print -quit | grep -q .; then
    die 'Installed system-Qt package contains bundled Qt libraries or plugins'
fi

find_system_plugin() {
    find /usr/lib -path "*/qt5/plugins/$1" -type f -print -quit 2>/dev/null
}
QXCB="$(find_system_plugin platforms/libqxcb.so)"
QSQLITE="$(find_system_plugin sqldrivers/libqsqlite.so)"
QSVG="$(find_system_plugin imageformats/libqsvg.so)"
QSVGICON="$(find_system_plugin iconengines/libqsvgicon.so)"
QFCITX="$(find_system_plugin platforminputcontexts/libfcitxplatforminputcontextplugin.so)"
[[ -n "$QXCB" ]] || die 'System Qt xcb platform plugin is not installed'
[[ -n "$QSQLITE" ]] || die 'System Qt SQLite driver plugin is not installed'
[[ -n "$QSVG" ]] || die 'System Qt SVG image plugin is not installed'
[[ -n "$QSVGICON" ]] || die 'System Qt SVG icon engine plugin is not installed'

check_elf() {
    local elf="$1" strict_gccia="${2:-no}" machine max_glibc max_glibcxx host_glibc newest resolved
    readelf -h "$elf" >/dev/null 2>&1 || die "Not an ELF file: $elf"
    machine="$(LC_ALL=C readelf -h "$elf" | sed -n 's/^[[:space:]]*Machine:[[:space:]]*//p')"
    [[ "$machine" == "$ELF_MACHINE" ]] || die "Wrong ELF architecture: $elf ($machine)"
    max_glibc="$(LC_ALL=C readelf --version-info "$elf" 2>/dev/null \
        | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)*' | sed 's/^GLIBC_//' | sort -Vu | tail -n1 || true)"
    host_glibc="$(ldd --version | sed -n '1s/.* \([0-9][0-9.]*\)$/\1/p')"
    if [[ -n "$max_glibc" ]]; then
        newest="$(printf '%s\n%s\n' "$host_glibc" "$max_glibc" | sort -V | tail -n1)"
        [[ "$newest" == "$host_glibc" ]] \
            || die "$elf requires GLIBC_$max_glibc, newer than host glibc $host_glibc"
    fi
    if [[ "$strict_gccia" == yes ]]; then
        max_glibcxx="$(LC_ALL=C readelf --version-info "$elf" 2>/dev/null \
            | grep -oE 'GLIBCXX_[0-9]+(\.[0-9]+)*' | sed 's/^GLIBCXX_//' | sort -Vu | tail -n1 || true)"
        if [[ -n "$max_glibcxx" ]]; then
            newest="$(printf '%s\n%s\n' '3.4.21' "$max_glibcxx" | sort -V | tail -n1)"
            [[ "$newest" == '3.4.21' ]] \
                || die "$elf requires GLIBCXX_$max_glibcxx, newer than declared libstdc++6 (>= 5.1)"
        fi
    fi
    resolved="$(env -u LD_LIBRARY_PATH -u LD_PRELOAD LC_ALL=C ldd "$elf")" || die "ldd failed: $elf"
    [[ "$resolved" != *'not found'* ]] || die "Unresolved runtime dependency: $elf"$'\n'"$resolved"
    [[ "$resolved" != *'/usr/lib/kylinmemo/'* ]] || die "Dependency resolved to bundled path: $elf"$'\n'"$resolved"
}
check_elf "$BIN" yes
check_elf "$UPDATER" yes
check_elf "$QXCB"
check_elf "$QSQLITE"
check_elf "$QSVG"
check_elf "$QSVGICON"
[[ -z "$QFCITX" ]] || check_elf "$QFCITX"
readelf -d "$UPDATER" | grep -Eq 'libQt5(Gui|Widgets|Sql)\.so' \
    && die 'System updater helper unexpectedly links GUI/SQL Qt libraries'

# Branding postinst hook checks (preserve installed startup branding checks).
MANAGED_DESKTOP=/usr/local/share/applications/KylinMemo.desktop
MANAGED_ICON=/usr/local/share/kylinmemo/branding/active.svg
[[ -f "$MANAGED_DESKTOP" && -s "$MANAGED_DESKTOP" ]] \
    || die 'deb postinst did not create the managed branded desktop entry'
grep -Fq 'Name=KylinMemo CI Test Brand' "$MANAGED_DESKTOP" || die 'Branded desktop Name missing'
grep -Fq 'Name[zh_CN]=KylinMemo CI Test Brand' "$MANAGED_DESKTOP" || die 'Branded desktop zh_CN Name missing'
grep -Fq "Icon=$MANAGED_ICON" "$MANAGED_DESKTOP" || die 'Branded desktop Icon path missing'
[[ -f "$MANAGED_ICON" && -s "$MANAGED_ICON" ]] || die 'postinst did not install the branded SVG icon'
cmp -s "$BRAND_DIR/logo.svg" "$MANAGED_ICON" || die 'Branded SVG icon contents differ from source'
cmp -s "$INSPECT_DIR/expected.desktop" /usr/share/applications/KylinMemo.desktop \
    || die 'postinst modified the package-owned default desktop entry'
if grep -Fq 'KylinMemo CI Test Brand' /usr/share/applications/KylinMemo.desktop; then
    die 'Test brand leaked into the package-owned desktop entry'
fi
BRAND_LOG="$VERIFY_TMP/branding-refresh.log"
if ! env -u DISPLAY -u WAYLAND_DISPLAY -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH \
    -u QT_QPA_PLATFORM_PLUGIN_PATH HOME="$VERIFY_TMP/home" QT_DEBUG_PLUGINS=1 \
    "$BIN" --refresh-system-branding > "$BRAND_LOG" 2>&1; then
    tail -n 100 "$BRAND_LOG" >&2 || true
    die 'Headless --refresh-system-branding failed'
fi
grep -E 'loaded library.*libqsvg\.so' "$BRAND_LOG" >/dev/null \
    || { tail -n 100 "$BRAND_LOG" >&2 || true; die 'SVG image plugin was not loaded during branding refresh'; }

# Installed application startup smoke under Xvfb: xcb platform, SQLite DB,
# SVG icon engine for the graphical /etc SVG logo, and fcitx platform input
# context plugin load where the runtime package provides it (plugin load is not
# a full IME behavior test). The headless branding refresh above separately
# proves the QImageReader SVG image-format plugin; QIcon uses the icon engine.
SMOKE_LOG="$VERIFY_TMP/smoke.log"
if [[ -n "$QFCITX" ]]; then
    export QT_IM_MODULE=fcitx
else
    unset QT_IM_MODULE || true
    echo 'NOTE: fcitx platform input context plugin absent; skipping fcitx plugin-load smoke'
fi
set +e
env -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u QT_QPA_PLATFORM \
    HOME="$VERIFY_TMP/home" XDG_CONFIG_HOME="$VERIFY_TMP/config" \
    XDG_DATA_HOME="$VERIFY_TMP/data" XDG_CACHE_HOME="$VERIFY_TMP/cache" \
    XDG_STATE_HOME="$VERIFY_TMP/state" XDG_RUNTIME_DIR="$VERIFY_TMP/runtime" \
    TMPDIR="$VERIFY_TMP/tmp" \
    QT_QPA_PLATFORM=xcb QT_DEBUG_PLUGINS=1 \
    timeout --signal=TERM --kill-after=3s 25s \
    dbus-run-session -- xvfb-run -a -s '-screen 0 1280x800x24' \
    "$BIN" --smoke-test --data-dir "$VERIFY_TMP/data/app" > "$SMOKE_LOG" 2>&1
SMOKE_RESULT=$?
set -e
tail -n 120 "$SMOKE_LOG"
[[ "$SMOKE_RESULT" == 0 ]] || die "Installed --smoke-test failed or did not exit automatically (exit $SMOKE_RESULT)"
grep -E 'loaded library.*libqxcb\.so' "$SMOKE_LOG" >/dev/null \
    || die 'System xcb platform plugin was not loaded'
grep -E 'loaded library.*libqsqlite\.so' "$SMOKE_LOG" >/dev/null \
    || die 'System SQLite driver plugin was not loaded'
grep -E 'loaded library.*libqsvgicon\.so' "$SMOKE_LOG" >/dev/null \
    || die 'System SVG icon engine plugin was not loaded during graphical app startup'
if [[ -n "$QFCITX" ]]; then
    grep -E 'loaded library.*libfcitxplatforminputcontextplugin\.so' "$SMOKE_LOG" >/dev/null \
        || { tail -n 120 "$SMOKE_LOG" >&2 || true; die 'fcitx platform input context plugin was not loaded'; }
fi
[[ -s "$VERIFY_TMP/data/app/kylinmemo.db" ]] || die 'Installed application did not initialize its SQLite database'
echo "==> Offline install, ELF/version/arch/Depends checks, branding and xcb/SQLite/SVG/fcitx plugin-load smoke passed on $DISTRO"

# prerm remove must clear only its managed branding override; user/system config
# and package-owned files are handled separately.
if ! dpkg -r kylinmemo > "$VERIFY_TMP/remove.log" 2>&1; then
    tail -n 100 "$VERIFY_TMP/remove.log" >&2 || true
    die 'dpkg -r kylinmemo failed'
fi
[[ "$(dpkg-query -W -f='${Status}' kylinmemo 2>/dev/null || true)" != 'install ok installed' ]] \
    || die 'kylinmemo is still installed after dpkg -r'
[[ ! -e "$MANAGED_DESKTOP" && ! -L "$MANAGED_DESKTOP" ]] \
    || die 'prerm did not remove the managed branded desktop entry'
[[ ! -e "$MANAGED_ICON" && ! -L "$MANAGED_ICON" ]] \
    || die 'prerm did not remove the managed branded icon'
[[ -f "$BRAND_DIR/branding.json" && -f "$BRAND_DIR/logo.svg" ]] \
    || die 'prerm touched administrator branding source files'
[[ ! -e /usr/bin/kylinmemo && ! -e /usr/lib/kylinmemo/kylinmemo-updater ]] \
    || die 'dpkg -r left installed program files behind'
rm -rf -- "$BRAND_DIR"
rmdir -- /etc/kylinmemo 2>/dev/null || true
echo "==> Branding postinst/prerm and uninstall cleanup checks passed on $DISTRO"
