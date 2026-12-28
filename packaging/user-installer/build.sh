#!/usr/bin/env bash
# Run immediately after build-deb.sh in the Xenial builder:
# bash packaging/user-installer/build.sh dist/kylinmemo_<v>_<arch>.deb dist
#
# The user-level archive keeps the established user-bundle filename,
# install-info identity and transaction protocol, but its payload is derived
# from the ordinary system-Qt deb. It carries no Qt libraries or plugins and
# relies on the target desktop's system Qt. Only this builder uses dpkg-deb;
# no maintainer scripts or system package manager participate in the user
# install, upgrade or uninstall.
set -euo pipefail
here="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "$here/payload.sh"
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
[[ $# == 2 && -f "$1" && -n "$2" ]] || die 'Usage: build.sh <ordinary-system-qt.deb> <output-dir>'

qmake="${QMAKE:-qmake}"
if [[ -z "${QT_SELECT:-}" ]]; then export QT_SELECT=qt5; fi
qmake="$(command -v -- "$qmake" || true)"
for tool in dpkg-deb g++ readelf ldd tar sha256sum install; do
    command -v "$tool" >/dev/null || die "Missing builder tool: $tool"
done
[[ -n "$qmake" && -x "$qmake" ]] || die 'qmake is required (install Qt 5.5.1 development files)'
[[ "$("$qmake" -query QT_VERSION)" == 5.5.1 ]] || die 'Build against the Xenial distro Qt 5.5.1'
headers="$("$qmake" -query QT_INSTALL_HEADERS)"
libs="$("$qmake" -query QT_INSTALL_LIBS)"

input="$(readlink -e -- "$1")"
[[ -n "$input" && -f "$input" ]] || die 'Input package does not exist'
[[ "$(dpkg-deb -f "$input" Package)" == kylinmemo ]] || die 'Not a KylinMemo package'
arch="$(dpkg-deb -f "$input" Architecture)"
version="$(dpkg-deb -f "$input" Version)"
[[ "$version" =~ ^$version_pattern$ ]] || die 'Expected a strict X.Y.Z package version'
[[ -n "$arch" && "$arch" == "$(native_arch)" ]] || die 'This must be a native build matching the host architecture'
if [[ -f "$input.sha256" ]]; then
    hash="$(sha256sum < "$input")"
    read -r expected _ < "$input.sha256"
    [[ "${hash%% *}" == "$expected" ]] || die 'Input package checksum mismatch'
fi

mkdir -p -- "$2"
out="$(cd -P -- "$2" && pwd)"
name="kylinmemo_${version}_${arch}_user-bundle"
archive="$name.tar.gz"
for output in "$out/$archive" "$out/$archive.sha256"; do
    [[ ! -e "$output" && ! -L "$output" ]] || die "Refusing to overwrite $output"
done
work="$(mktemp -d "$out/.user-installer.XXXXXXXX")"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/extracted"
dpkg-deb -x "$input" "$work/extracted"
regular_tree "$work/extracted" || die 'Unexpected links or special files in input package'

info="$work/extracted/usr/share/kylinmemo/install-info.json"
[[ -f "$info" ]] || die 'Input package has no install-info.json'
identity "$version" "$arch" system-qt | cmp -s - "$info" \
    || die 'Expected input package with matching system-qt identity'
[[ -f "$work/extracted/usr/bin/kylinmemo" && -x "$work/extracted/usr/bin/kylinmemo" ]] \
    || die 'Input package is missing /usr/bin/kylinmemo'
[[ -f "$work/extracted/usr/lib/kylinmemo/kylinmemo-updater" && -x "$work/extracted/usr/lib/kylinmemo/kylinmemo-updater" ]] \
    || die 'Input package is missing /usr/lib/kylinmemo/kylinmemo-updater'
for entry in "$work/extracted/usr/bin"/*; do
    [[ "${entry##*/}" == kylinmemo ]] || die "Unexpected file in input package: $entry"
done
for entry in "$work/extracted/usr/lib/kylinmemo"/*; do
    [[ "${entry##*/}" == kylinmemo-updater ]] || die "Unexpected file in input package: $entry"
done
if find "$work/extracted" \( -name 'libQt5*.so*' -o -name 'libqxcb.so' -o -name 'libqsqlite.so' \
        -o -name 'libqsvg.so' -o -path '*/plugins/*' \) -print -quit | grep -q .; then
    die 'Input package unexpectedly carries bundled Qt libraries or plugins'
fi

prefix="$work/$name"
mkdir -p "$prefix/bin" "$prefix/lib/kylinmemo"
mv -T -- "$work/extracted/usr/bin/kylinmemo" "$prefix/lib/kylinmemo/kylinmemo"
mv -T -- "$work/extracted/usr/lib/kylinmemo/kylinmemo-updater" "$prefix/lib/kylinmemo/kylinmemo-updater"
rmdir -- "$work/extracted/usr/bin" "$work/extracted/usr/lib/kylinmemo" "$work/extracted/usr/lib"
mv -T -- "$work/extracted/usr/share" "$prefix/share"
rmdir -- "$work/extracted/usr" "$work/extracted"
[[ ! -e "$work/extracted" ]] || die 'Unexpected top-level entries in input package'
install -m 0755 -- "$here/launcher.sh" "$prefix/bin/kylinmemo"
install -m 0644 -- "$here/transaction.sh" "$prefix/bin/kylinmemo-setup.sh"
install -m 0644 -- "$here/payload.sh" "$prefix/bin/payload.sh"
install -m 0644 -- "$here/readme.zh_CN.txt" "$prefix/使用说明.txt"
info="$prefix/share/kylinmemo/install-info.json"
identity "$version" "$arch" user-bundle > "$info"

# A file manager launches this ELF directly, not a shell script or .desktop
# file that needs a trust flag. It links the desktop's system Qt; no RPATH,
# preloaded bundle library or bundled plugins are embedded or required.
installer="$prefix/安装麒麟备忘录"
g++ -std=c++14 -O2 -fPIC -s -Wall -Wextra -DQT_NO_DEBUG \
    "-DSETUP_VERSION=\"$version\"" "-DSETUP_ARCH=\"$arch\"" \
    -I"$headers" -I"$headers/QtCore" -I"$headers/QtGui" -I"$headers/QtWidgets" \
    "$here/installer.cpp" -o "$installer" -L"$libs" \
    -lQt5Widgets -lQt5Gui -lQt5Core
case "$arch" in
    arm64) machine='AArch64';;
    amd64) machine='Advanced Micro Devices X86-64';;
esac
updater="$prefix/lib/kylinmemo/kylinmemo-updater"
for elf in "$installer" "$prefix/lib/kylinmemo/kylinmemo" "$updater"; do
    header="$(LC_ALL=C readelf -h "$elf")" || die "Cannot read ELF header: $elf"
    [[ "$header" == *"$machine"* ]] || die "Wrong ELF architecture: $elf"
done
installer_dynamic="$(LC_ALL=C readelf -d "$installer")"
if grep -Eq '\((RPATH|RUNPATH)\).*\$ORIGIN' <<< "$installer_dynamic"; then
    die 'Installer must not use a bundled-Qt $ORIGIN RPATH/RUNPATH'
fi
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$installer")" || die 'ldd failed for installer'
[[ "$resolved" != *'not found'* ]] || die "Missing installer dependencies: $resolved"
[[ "$resolved" != *"$prefix/"* && "$resolved" != *"$work/"* ]] \
    || die "Installer must resolve Qt from the system, not the payload: $resolved"
for qt in Core Gui Widgets; do
    grep -Eq "libQt5${qt}\\.so\\.5 => /(usr/)?lib/" <<< "$resolved" \
        || die "System Qt5$qt did not resolve for the installer"
done
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$prefix/lib/kylinmemo/kylinmemo")" \
    || die 'ldd failed for application'
[[ "$resolved" != *'not found'* ]] || die "Missing application dependencies: $resolved"
[[ "$resolved" != *"$prefix/"* && "$resolved" != *"$work/"* ]] \
    || die "Application must resolve Qt from the system, not the payload: $resolved"
for qt in Core Gui Widgets Sql Network Svg; do
    grep -Eq "libQt5${qt}\\.so\\.5 => /(usr/)?lib/" <<< "$resolved" \
        || die "System Qt5$qt did not resolve for the application"
done
updater_dynamic="$(LC_ALL=C readelf -d "$updater")"
for qt in Gui Widgets Sql; do
    [[ "$updater_dynamic" != *"libQt5$qt.so.5"* ]] \
        || die "kylinmemo-updater must not depend on Qt5$qt"
done
resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$updater")" || die 'ldd failed for updater'
[[ "$resolved" != *'not found'* ]] || die "Missing updater dependencies: $resolved"
[[ "$resolved" != *"$prefix/"* && "$resolved" != *"$work/"* ]] \
    || die "Updater must resolve Qt from the system, not the payload: $resolved"
grep -Eq 'libQt5Core\.so\.5 => /(usr/)?lib/' <<< "$resolved" \
    || die 'kylinmemo-updater system Qt5Core did not resolve'
if find "$prefix" \( -name 'libQt5*.so*' -o -path '*/plugins/*' \) -print -quit | grep -q .; then
    die 'User bundle must not carry Qt libraries or plugins'
fi

payload_manifest "$prefix" > "$prefix/.kylinmemo-files"
check_payload "$prefix" || die 'Incomplete user installer payload'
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
