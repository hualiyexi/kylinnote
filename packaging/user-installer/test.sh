#!/usr/bin/env bash
# No arguments: synthetic transactions on Linux, no Qt or display required.
# With a built tar.gz: also run the actual UI + app in a fresh system-Qt runtime
# image prepared by packaging/test-runtime.sh --prepare, before any system deb
# is installed:
# docker run --rm --network none --user 1000:1000 -v "$PWD":/src:ro -w /src \
#   <image> bash packaging/user-installer/test.sh dist/*_user-bundle.tar.gz
set -euo pipefail
umask 077
[[ $EUID != 0 && $# -le 1 ]] || { printf 'Run as a regular user: test.sh [archive.tar.gz]\n' >&2; exit 2; }
here="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "$here/payload.sh"
scratch="$(mktemp -d /tmp/kylinmemo-installer.XXXXXXXX)"
trap 'rm -rf -- "$scratch"' EXIT
export LC_ALL=C.UTF-8 PATH="$scratch/tools:/usr/bin:/bin" TMPDIR="$scratch/tmp"
export XDG_RUNTIME_DIR="$scratch/runtime" XDG_CACHE_HOME="$scratch/cache" XDG_STATE_HOME="$scratch/state"
export DBUS_SESSION_BUS_ADDRESS="unix:path=$scratch/no-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$scratch/no-bus"
unset XAUTHORITY DISPLAY LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH KYLINMEMO_UPDATE_INSTALL_INFO_PATH
mkdir "$scratch/tools" "$TMPDIR" "$XDG_RUNTIME_DIR"
# The clean runtime image deliberately has no browser. The installer may only
# check for one, never invoke it during its isolated smoke startup.
for cmd in xdg-open chromium; do
    printf '#!/bin/sh\ntouch "%s/browser-was-launched"\nexit 1\n' "$scratch" > "$scratch/tools/$cmd"
    chmod +x "$scratch/tools/$cmd"
done

fail() { printf 'TEST FAILED: %s\n' "$*" >&2; exit 1; }
reject() {
    local expected="$1"; shift
    if "$@" > "$scratch/rejection" 2>&1; then fail "unexpected success: $*"; fi
    [[ $(<"$scratch/rejection") == *"$expected"* ]] || fail "expected $expected; got $(<"$scratch/rejection")"
}
new_home() {
    export HOME="$scratch/$1/用户 甲" XDG_DATA_HOME="$scratch/$1/菜单 目录" XDG_CONFIG_HOME="$scratch/$1/设置 目录"
    export KYLINMEMO_DATA_DIR="$HOME/.local/share/kylinmemo"
    root="$HOME/.local/opt/kylinmemo"
    current="$root/current"
    menu="$XDG_DATA_HOME/applications/KylinMemo-User.desktop"
    start="$XDG_CONFIG_HOME/autostart/kylinmemo-user.desktop"
    mkdir -p -- "$KYLINMEMO_DATA_DIR/attachments" "$KYLINMEMO_DATA_DIR/updates/backups" "${start%/*}" "${menu%/*}"
    for item in kylinmemo.db settings.ini attachments/photo.png updates/backups/tasks.klb; do
        printf 'preserve' > "$KYLINMEMO_DATA_DIR/$item"
    done
}
check_data() {
    local item
    for item in kylinmemo.db settings.ini attachments/photo.png updates/backups/tasks.klb; do
        [[ $(<"$KYLINMEMO_DATA_DIR/$item") == preserve ]] || fail "data changed: $item"
    done
    [[ ! -e $scratch/browser-was-launched ]] || fail 'attempted to launch a browser'
}
fixture() {
    local dir="$1" version="$2" arch="${3:-$(native_arch)}" variant="${4:-user-bundle}" item
    local with_helper="${5:-yes}"
    mkdir -p -- "$dir/bin" "$dir/lib/kylinmemo" "$dir/share/kylinmemo/web/assets" "$dir/share/icons/hicolor/scalable/apps"
    for item in index.html assets/app.js assets/app.css; do
        printf 'offline fixture\n' > "$dir/share/kylinmemo/web/$item"
    done
    cp -- "$here/transaction.sh" "$dir/bin/kylinmemo-setup.sh"
    cp -- "$here/payload.sh" "$dir/bin/"
    identity "$version" "$arch" "$variant" > "$dir/share/kylinmemo/install-info.json"
    printf 'fixture\n' > "$dir/share/icons/hicolor/scalable/apps/kylinmemo.svg"
    printf '#!/bin/sh\nexit 1\n' > "$dir/安装麒麟备忘录"
    printf '#!/bin/sh\nexec "$(dirname "$0")/../lib/kylinmemo/kylinmemo" "$@"\n' > "$dir/bin/kylinmemo"
    # shellcheck disable=SC2016
    printf '%s\n' '#!/bin/bash' 'set -eu' \
        '[[ $1 == --background && $2 == --smoke-test && $3 == --data-dir && $4 == "$HOME/data" ]]' \
        '[[ $HOME == */.kylinmemo-stage.*/probe && $PWD == "$HOME" && -z ${KYLINMEMO_DATA_DIR:-} ]]' \
        'mkdir -p "$4"; printf ok > "$4/kylinmemo.db"' > "$dir/lib/kylinmemo/kylinmemo"
    chmod +x "$dir/安装麒麟备忘录" "$dir/bin/kylinmemo" "$dir/lib/kylinmemo/kylinmemo"
    # with_helper=yes models post-updater archives; with_helper=no models pre-updater
    # payloads that are still validated as retained versions during upgrades/uninstalls.
    # Exact membership is always pinned by .kylinmemo-files regardless of presence.
    if [[ $with_helper == yes ]]; then
        printf '#!/bin/sh\nexit 0\n' > "$dir/lib/kylinmemo/kylinmemo-updater"
        chmod +x "$dir/lib/kylinmemo/kylinmemo-updater"
    fi
    payload_manifest "$dir" > "$dir/.kylinmemo-files"
}
transaction() { /bin/bash -p "$1/bin/kylinmemo-setup.sh" "$2"; }

new_home '模拟环境 %'
first="$scratch/离线 包 1"
second="$scratch/离线 包 2"
wrong="$scratch/错误身份"
fixture "$first" 1.9.0
fixture "$second" 1.10.0
fixture "$wrong" 1.9.0 other
reject '架构' transaction "$wrong" install
fixture "$wrong" 1.9.0 "$(native_arch)" bundled-qt
reject '安装身份' transaction "$wrong" install
for asset in index.html assets/app.js assets/app.css; do
    fixture "$wrong" 1.9.0
    rm -- "$wrong/share/kylinmemo/web/$asset"
    payload_manifest "$wrong" > "$wrong/.kylinmemo-files"
    reject '安装包不完整' transaction "$wrong" install
done
mkdir "$root"
reject '受管目录' transaction "$first" install
rmdir "$root"
ln -s -- "$KYLINMEMO_DATA_DIR" "$root"
reject '路径不安全' transaction "$first" install
rm -- "$root"
ln -s -- "$KYLINMEMO_DATA_DIR/settings.ini" "$menu"
reject '菜单不属于' transaction "$first" install
rm -- "$menu"
ln -s -- "$KYLINMEMO_DATA_DIR" "$first/extra"
reject '安装包不完整' transaction "$first" install
rm -- "$first/extra"
[[ ! -e $root ]] || fail 'failed install published an entry'

transaction "$first" install
previous="$(readlink -- "$current")"
[[ $previous == versions/1.9.0-* && -x $current/bin/kylinmemo ]] || fail 'wrong first entry'
expected="Exec=\"${current//%/%%}/bin/kylinmemo\""
grep -Fxq "$expected" "$menu" || fail 'desktop Exec quoting'
grep -Fxq "Icon=$current/share/icons/hicolor/scalable/apps/kylinmemo.svg" "$menu" || fail 'desktop Icon'
grep -Fxq 'Name[zh_CN]=麒麟备忘录（用户版）' "$menu" || fail 'brand menu Name'
grep -Fxq 'Name[zh_CN]=卸载麒麟备忘录（用户版）' "$menu" || fail 'brand menu action Name'
grep -Fq '安装麒麟备忘录' "$menu" || fail 'technical uninstaller filename'
printf '%s\n' '[Desktop Entry]' 'X-KylinMemo-Managed=user-bundle' "$expected --background" > "$start"
cp -- "$menu" "$scratch/old-menu"
ln -sfnT -- "$KYLINMEMO_DATA_DIR" "$current"
reject '非受管版本' transaction "$first" uninstall
ln -sfnT -- "$previous" "$current"
chmod 0777 "$root"
reject '本人管理' transaction "$second" install
chmod 0700 "$root"
printf '#!/bin/sh\nprintf "Avail\\n0\\n"\n' > "$scratch/tools/df"
chmod +x "$scratch/tools/df"
reject '空间不足' transaction "$second" install
rm -- "$scratch/tools/df"
(
    exec 8< "$HOME/.local/opt"
    flock -n 8
    reject '已有安装' transaction "$second" install
)
printf 'damaged' >> "$second/share/kylinmemo/web/index.html"
reject '安装包不完整' transaction "$second" install
fixture "$second" 1.10.0
printf '#!/bin/sh\nexit 7\n' > "$second/lib/kylinmemo/kylinmemo"
payload_manifest "$second" > "$second/.kylinmemo-files"
reject '启动检查失败' transaction "$second" install
fixture "$second" 1.10.0
# Fail the last rename after staging, not merely an early input check.
printf '%s\n' '#!/bin/sh' 'if [ "$1" = -Tf ]; then printf commit-failed >&2; exit 7; fi' \
    'exec /bin/mv "$@"' > "$scratch/tools/mv"
chmod +x "$scratch/tools/mv"
reject 'commit-failed' transaction "$second" install
rm -- "$scratch/tools/mv"
[[ $(readlink -- "$current") == "$previous" ]] && cmp -s "$menu" "$scratch/old-menu" || fail 'broken rollback'
releases=("$root"/versions/*)
[[ ${#releases[@]} == 1 ]] || fail 'failed update left an unpublished release'
# A previous release must still block installation after current switches away
# from it. Use a real ELF because /proc/<pid>/exe names the interpreter for scripts.
(
    old_executable="$root/$previous/lib/kylinmemo/kylinmemo"
    cp -- /bin/sleep "$old_executable"
    payload_manifest "$root/$previous" > "$root/$previous/.kylinmemo-files"
    "$old_executable" 30 &
    running_pid=$!
    trap 'kill "$running_pid" 2>/dev/null || true; wait "$running_pid" 2>/dev/null || true' EXIT
    reject '仍在运行' transaction "$second" install
)
transaction "$second" install
[[ $(readlink -- "$current") == versions/1.10.0-* && -x $root/$previous/bin/kylinmemo ]] || fail 'numeric upgrade or retention'
reject '较旧' transaction "$first" install
transaction "$second" install
releases=("$root"/versions/*)
[[ ${#releases[@]} == 2 ]] || fail 'did not prune old releases'
check_data
printf 'not managed' > "$current/personal.txt"
reject '已保留' transaction "$current" uninstall
[[ $(<"$current/personal.txt") == 'not managed' ]] || fail 'unrelated file deleted'
rm -- "$current/personal.txt"
transaction "$current" uninstall
[[ ! -e $root && ! -e $menu && ! -e $start ]] || fail 'uninstall incomplete'
check_data

# Retained pre-updater payload compatibility: release without helper on disk
# still validates and upgrades to a newer payload carrying the helper.
new_home '升级兼容'
legacy_src="$scratch/旧离线包 1"
fixture "$legacy_src" 1.9.0 "$(native_arch)" user-bundle no
fixture "$second" 1.10.0 "$(native_arch)" user-bundle yes
[[ ! -e $legacy_src/lib/kylinmemo/kylinmemo-updater ]] || fail 'legacy fixture has helper'
check_payload "$legacy_src" || fail 'check_payload rejected pre-updater payload'
transaction "$legacy_src" install
[[ $(readlink -- "$current") == versions/1.9.0-* ]] || fail 'legacy payload install failed'
transaction "$second" install
[[ $(readlink -- "$current") == versions/1.10.0-* ]] || fail 'upgrade over retained payload failed'
grep -Fxq 'Name[zh_CN]=麒麟备忘录（用户版）' "$menu" || fail 'managed menu not kept after upgrade'
# A second cycle where the retained previous release is a pre-updater release and
# current is a new payload: both must pass check_payload inside transaction.sh.
third="$scratch/新离线包 1.11.0"
fixture "$third" 1.11.0
transaction "$third" install
[[ $(readlink -- "$current") == versions/1.11.0-* ]] || fail 'second upgrade failed'
check_data

# Exact file-set check via .kylinmemo-files catches deleting or adding a helper file.
helper_backup="$scratch/helper-bak"
cp -- "$current/lib/kylinmemo/kylinmemo-updater" "$helper_backup"
rm -- "$current/lib/kylinmemo/kylinmemo-updater"
reject '已保留' transaction "$current" uninstall
cp -- "$helper_backup" "$current/lib/kylinmemo/kylinmemo-updater"
printf 'unexpected\n' > "$current/unexpected-file"
reject '已保留' transaction "$current" uninstall
rm -- "$current/unexpected-file"
check_data
transaction "$current" uninstall
[[ ! -e $root && ! -e $menu ]] || fail 'clean uninstall after legacy upgrade failed'
check_data

# Near-miss menu that contains the managed marker but is hand-modified must never be
# overwritten by install and never deleted by uninstall.
new_home '近似手工菜单保护'
transaction "$first" install
near_miss_copy="$scratch/near-miss-before"
printf '# user edited this menu\n' >> "$menu"
cp -- "$menu" "$near_miss_copy"
reject '同名应用菜单不属于' transaction "$second" install
cmp -s "$menu" "$near_miss_copy" || fail 'near-miss menu overwritten on failed install'
[[ $(readlink -- "$current") == versions/1.9.0-* ]] || fail 'current switched despite foreign menu'
transaction "$first" uninstall
[[ ! -e $root && -f $menu ]] || fail 'uninstall removed near-miss manual menu'
cmp -s "$menu" "$near_miss_copy" || fail 'manual menu modified by uninstall'
check_data

new_home '转义 $x "a" `b` \c'
transaction "$first" install
expected='Exec="'"$scratch"'/转义 \\$x \\"a\\" \\`b\\` \\\\c/用户 甲/.local/opt/kylinmemo/current/bin/kylinmemo"'
grep -Fxq "$expected" "$menu" || fail 'reserved Exec characters'
printf '%s\n' '[Desktop Entry]' 'X-KylinMemo-Managed=user-bundle' 'Exec=/usr/bin/kylinmemo --background' > "$start"
printf 'other program' > "$menu"
transaction "$current" uninstall
[[ -f $start && $(<"$menu") == 'other program' ]] || fail 'removed an unrelated launcher'
check_data

new_home '默认用户目录'
unset XDG_DATA_HOME XDG_CONFIG_HOME
transaction "$first" install
[[ -f $HOME/.local/share/applications/KylinMemo-User.desktop ]] || fail 'default XDG menu directory'
mkdir -p "$HOME/.config/autostart"
ln -s -- "$KYLINMEMO_DATA_DIR/settings.ini" "$HOME/.config/autostart/kylinmemo-user.desktop"
transaction "$current" uninstall
[[ -L $HOME/.config/autostart/kylinmemo-user.desktop ]] || fail 'uninstalled an unowned autostart link'
check_data
printf '==> Synthetic offline install, upgrade, rollback, ownership and data-preservation tests passed\n'

if [[ $# == 1 ]]; then
    new_home '运行验证'
    archive="$(readlink -e -- "$1")"
    [[ -f $archive && $archive == *_user-bundle.tar.gz ]] || fail 'expected a user-bundle archive'
    if [[ -f $archive.sha256 ]]; then
        read -r expected _ < "$archive.sha256"
        actual="$(sha256sum < "$archive")"
        [[ ${actual%% *} == "$expected" ]] || fail 'archive checksum mismatch'
    fi
    unpack="$scratch/解压 路径"
    mkdir "$unpack"
    tar -xzf "$archive" -C "$unpack"
    installer="${archive##*/}"
    dir="$unpack/${installer%.tar.gz}"
    check_payload "$dir" || fail 'bad payload or lost executable permissions'
    [[ -f "$dir/lib/kylinmemo/kylinmemo-updater" && -x "$dir/lib/kylinmemo/kylinmemo-updater" ]] \
        || fail 'user-bundle archive is missing lib/kylinmemo/kylinmemo-updater'
    if find "$dir" \( -name 'libQt5*.so*' -o -name 'libqxcb.so' -o -name 'libqsqlite.so' \
            -o -name 'libqsvg.so' -o -path '*/plugins/*' \) -print -quit | grep -q .; then
        fail 'user-bundle archive must not bundle Qt libraries or plugins'
    fi
    [[ ! -e "$dir/plugins" && ! -e "$dir/lib/kylinmemo/plugins" ]] \
        || fail 'user-bundle archive must not carry a plugins directory'
    [[ ! -e "$dir/qt.conf" && ! -e "$dir/lib/kylinmemo/qt.conf" ]] \
        || fail 'user-bundle archive must not carry qt.conf'
    for elf in "$dir/安装麒麟备忘录" "$dir/lib/kylinmemo/kylinmemo" "$dir/lib/kylinmemo/kylinmemo-updater"; do
        resolved="$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$elf")" || fail "ldd failed: $elf"
        [[ $resolved != *'not found'* ]] || fail "missing system Qt dependency: $elf"
        [[ $resolved != *"$dir/"* ]] || fail "payload ELF resolved a library inside the payload: $elf"
        grep -Eq 'libQt5Core\.so\.5 => /(usr/)?lib/' <<< "$resolved" \
            || fail "system Qt5Core did not resolve for $elf"
    done
    grep -Eq 'libQt5Widgets\.so\.5 => /(usr/)?lib/' \
        <<< "$(env -u LD_LIBRARY_PATH LC_ALL=C ldd "$dir/安装麒麟备忘录")" \
        || fail 'system Qt5Widgets did not resolve for installer'
    x11=(timeout -k 3s 60s xvfb-run -a -s '-screen 0 1280x800x24')
    QT_DEBUG_PLUGINS=1 "${x11[@]}" "$dir/安装麒麟备忘录" --check-ui > "$scratch/gui.log" 2>&1 \
        || { tail -n 80 "$scratch/gui.log"; fail 'installer UI did not load'; }
    grep -E 'loaded library.*libqxcb\.so' "$scratch/gui.log" >/dev/null || fail 'installer did not load xcb'
    "${x11[@]}" /bin/bash -p "$dir/bin/kylinmemo-setup.sh" install
    first_entry="$(readlink -- "$current")"
    grep -Fxq "Exec=\"$current/bin/kylinmemo\"" "$menu" || fail 'wrong real-app menu'
    grep -Fq '"variant": "user-bundle"' "$current/share/kylinmemo/install-info.json" || fail 'wrong installation identity'
    QT_DEBUG_PLUGINS=1 "${x11[@]}" "$current/bin/kylinmemo" --background --smoke-test --data-dir "$scratch/app data" \
        > "$scratch/app.log" 2>&1 \
        || { tail -n 80 "$scratch/app.log"; fail 'real application smoke failed'; }
    grep -E 'loaded library.*libqxcb\.so' "$scratch/app.log" >/dev/null || fail 'application did not load system xcb'
    grep -E 'loaded library.*libqsqlite\.so' "$scratch/app.log" >/dev/null || fail 'application did not load system SQLite'
    [[ -s "$scratch/app data/kylinmemo.db" ]] || fail 'real application did not initialize SQLite'
    "${x11[@]}" /bin/bash -p "$dir/bin/kylinmemo-setup.sh" install
    [[ $(readlink -- "$current") != "$first_entry" ]] || fail 'real reinstall did not switch versions'
    "${x11[@]}" "$current/安装麒麟备忘录" --check-ui
    transaction "$current" uninstall
    [[ ! -e $root && ! -e $menu ]] || fail 'real uninstall incomplete'
    check_data
    printf '==> System-Qt GUI, application startup, reinstall and uninstall passed\n'
fi
