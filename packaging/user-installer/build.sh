#!/usr/bin/env bash
# Run immediately after build-deb.sh --bundle-qt in the same legacy builder:
# QMAKE="$QT_PREFIX/bin/qmake" bash packaging/user-installer/build.sh BUNDLE.deb dist
# Only the builder uses dpkg-deb. No maintainer scripts or package installer
# participate in the user install, upgrade or uninstall.
set -euo pipefail
here="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "$here/payload.sh"
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
[[ $# == 2 && -f "$1" && -n "$2" ]] || die 'Usage: build.sh <bundle.deb> <output-dir>'
for tool in dpkg-deb g++ readelf ldd tar sha256sum; do
    command -v "$tool" >/dev/null || die "Missing builder tool: $tool"
done
bundle="$(readlink -e -- "$1")"
[[ $(dpkg-deb -f "$bundle" Package) == kylinlist ]] || die 'Not a KylinList package'
arch="$(dpkg-deb -f "$bundle" Architecture)"
version="$(dpkg-deb -f "$bundle" Version)"
[[ $version =~ ^$version_pattern$ ]] || die 'Expected a strict X.Y.Z package version'
[[ $arch == "$(native_arch)" && -n $arch ]] || die 'This must be a native bundle build'
if [[ -f "$bundle.sha256" ]]; then
    hash="$(sha256sum < "$bundle")"
    read -r expected _ < "$bundle.sha256"
    [[ ${hash%% *} == "$expected" ]] || die 'Input package checksum mismatch'
fi

qmake="${QMAKE:-$here/../../build-qt-legacy/qt-5.12.8/bin/qmake}"
if [[ -z ${QMAKE:-} && ! -x $qmake ]]; then qmake=qmake; fi
[[ $("$qmake" -query QT_VERSION) == 5.12.8 ]] || die 'Build with the bundle Qt 5.12.8 qmake'
headers="$("$qmake" -query QT_INSTALL_HEADERS)"
libs="$("$qmake" -query QT_INSTALL_LIBS)"
mkdir -p -- "$2"
out="$(cd -P -- "$2" && pwd)"
name="kylinlist_${version}_${arch}_user-bundle"
archive="$name.tar.gz"
for output in "$out/$archive" "$out/$archive.sha256"; do
    [[ ! -e "$output" && ! -L "$output" ]] || die "Refusing to overwrite $output"
done
work="$(mktemp -d "$out/.user-installer.XXXXXXXX")"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/extracted"
dpkg-deb -x "$bundle" "$work/extracted"
prefix="$work/$name"
regular_tree "$work/extracted" || die 'Unexpected links or special files in bundle'
mv -T -- "$work/extracted/usr" "$prefix"
info="$prefix/share/kylinlist/install-info.json"
identity "$version" "$arch" bundled-qt | cmp -s - "$info" || die 'Expected matching bundled-qt identity'
identity "$version" "$arch" user-bundle > "$info"
for item in libQt5Core.so.5 libQt5Gui.so.5 libQt5Widgets.so.5 libQt5Sql.so.5 libQt5Network.so.5 \
        libQt5Svg.so.5 libQt5XcbQpa.so.5 plugins/platforms/libqxcb.so plugins/sqldrivers/libqsqlite.so \
        plugins/imageformats/libqsvg.so plugins/iconengines/libqsvgicon.so qt.conf; do
    [[ -f "$prefix/lib/kylinlist/$item" ]] || die "Incomplete bundle: $item"
done

# A file manager launches this ELF directly, not a shell script or a .desktop
# file that needs a trust flag. DT_RPATH (not RUNPATH) covers transitive Qt
# dependencies too. Neither the builder prefix nor LD_LIBRARY_PATH is needed.
# libqxcb.so has RUNPATH $ORIGIN/../../lib, which assumes Qt's own prefix
# layout; preload the bundled XcbQpa directly so the plugin's DT_NEEDED
# resolves inside our flattened lib/kylinlist layout as well.
installer="$prefix/安装麒麟清单"
g++ -std=c++14 -O2 -fPIC -s -Wall -Wextra -DQT_NO_DEBUG \
    "-DSETUP_VERSION=\"$version\"" "-DSETUP_ARCH=\"$arch\"" \
    -I"$headers" -I"$headers/QtCore" -I"$headers/QtGui" -I"$headers/QtWidgets" \
    "$here/installer.cpp" -o "$installer" -L"$libs" -Wl,-rpath-link,"$libs" \
    '-Wl,--disable-new-dtags,-rpath,$ORIGIN/lib/kylinlist' \
    -lQt5Widgets -lQt5Gui -lQt5Core -Wl,--no-as-needed -lQt5XcbQpa -Wl,--as-needed
printf '[Paths]\nPlugins = lib/kylinlist/plugins\nLibraries = lib/kylinlist\n' > "$prefix/qt.conf"
install -m 0644 -- "$here/transaction.sh" "$prefix/bin/kylinlist-setup.sh"
install -m 0644 -- "$here/payload.sh" "$prefix/bin/payload.sh"
install -m 0644 -- "$here/readme.zh_CN.txt" "$prefix/使用说明.txt"
case $arch in
    arm64) machine='AArch64';;
    amd64) machine='Advanced Micro Devices X86-64';;
esac
updater="$prefix/lib/kylinlist/kylinlist-updater"
[[ -f "$updater" && ! -L "$updater" && -x "$updater" ]] \
    || die 'Missing or non-executable bundled kylinlist-updater helper'
for elf in "$installer" "$prefix/lib/kylinlist/kylinlist" "$updater"; do
    header="$(LC_ALL=C readelf -h "$elf")"
    [[ $header == *"$machine"* ]] || die "Wrong ELF architecture: $elf"
done
installer_needed="$(LC_ALL=C readelf -d "$installer")"
[[ $installer_needed == *'[libQt5XcbQpa.so.5]'* ]] || die 'Installer does not preload bundled Qt5XcbQpa'
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$installer")"
[[ $resolved != *'not found'* ]] || die "Missing installer dependencies: $resolved"
for qt in Core Gui Widgets XcbQpa; do
    [[ $resolved == *"libQt5$qt.so.5 => $prefix/lib/kylinlist/"* ]] || die "Qt5$qt did not resolve inside the bundle"
done
updater_dynamic="$(LC_ALL=C readelf -d "$updater")"
grep -Eq '\((RPATH|RUNPATH)\).*\$ORIGIN' <<< "$updater_dynamic" \
    || die 'kylinlist-updater lacks $ORIGIN RPATH/RUNPATH'
for qt in Gui Widgets Sql; do
    [[ $updater_dynamic != *"libQt5$qt.so.5"* ]] \
        || die "kylinlist-updater must not depend on Qt5$qt"
done
updater_resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$updater")"
[[ $updater_resolved != *'not found'* ]] \
    || die "Missing kylinlist-updater dependencies: $updater_resolved"
[[ $updater_resolved == *"libQt5Core.so.5 => $prefix/lib/kylinlist/"* ]] \
    || die 'kylinlist-updater Qt5Core did not resolve inside the bundle'
payload_manifest "$prefix" > "$prefix/.kylinlist-files"
check_payload "$prefix" || die 'Incomplete user installer'
(
    cd -- "$work"
    tar --owner=0 --group=0 --numeric-owner -czf "$archive" -- "$name"
    sha256sum "$archive" > "$archive.sha256"
)
ln -T -- "$work/$archive" "$out/$archive"
if ! ln -T -- "$work/$archive.sha256" "$out/$archive.sha256"; then
    [[ ! "$work/$archive" -ef "$out/$archive" ]] || rm -- "$out/$archive"
    die 'Could not publish checksum without overwriting'
fi
printf '==> Built %s\n' "$out/$archive"
