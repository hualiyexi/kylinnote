#!/usr/bin/env bash
# No arguments: synthetic transactions on Linux, no Qt or display required.
# With a built tar.gz: also run the actual UI + app in a fresh, no-system-Qt
# runtime image prepared by packaging/test-bundle.sh --prepare, before dpkg -i:
# docker run --rm --network none --user 1000:1000 -v "$PWD":/src:ro -w /src \
#   <image> bash packaging/user-installer/test.sh dist/*_user-bundle.tar.gz
set -euo pipefail
umask 077
[[ $EUID != 0 && $# -le 1 ]] || { printf 'Run as a regular user: test.sh [archive.tar.gz]\n' >&2; exit 2; }
here="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "$here/payload.sh"
scratch="$(mktemp -d /tmp/kylinlist-installer.XXXXXXXX)"
trap 'rm -rf -- "$scratch"' EXIT
export LC_ALL=C.UTF-8 PATH="$scratch/tools:/usr/bin:/bin" TMPDIR="$scratch/tmp"
export XDG_RUNTIME_DIR="$scratch/runtime" XDG_CACHE_HOME="$scratch/cache" XDG_STATE_HOME="$scratch/state"
export DBUS_SESSION_BUS_ADDRESS="unix:path=$scratch/no-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$scratch/no-bus"
unset XAUTHORITY DISPLAY LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH KYLINLIST_UPDATE_INSTALL_INFO_PATH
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
    export KYLINLIST_DATA_DIR="$HOME/.local/share/kylinlist"
    root="$HOME/.local/opt/kylinlist"
    current="$root/current"
    menu="$XDG_DATA_HOME/applications/KylinList-User.desktop"
    start="$XDG_CONFIG_HOME/autostart/kylinlist-user.desktop"
    mkdir -p -- "$KYLINLIST_DATA_DIR/attachments" "$KYLINLIST_DATA_DIR/updates/backups" "${start%/*}" "${menu%/*}"
    for item in kylinlist.db settings.ini attachments/photo.png updates/backups/tasks.klb; do
        printf 'preserve' > "$KYLINLIST_DATA_DIR/$item"
    done
}
check_data() {
    local item
    for item in kylinlist.db settings.ini attachments/photo.png updates/backups/tasks.klb; do
        [[ $(<"$KYLINLIST_DATA_DIR/$item") == preserve ]] || fail "data changed: $item"
    done
    [[ ! -e $scratch/browser-was-launched ]] || fail 'attempted to launch a browser'
}
fixture() {
    local dir="$1" version="$2" arch="${3:-$(native_arch)}" variant="${4:-user-bundle}" item
    mkdir -p -- "$dir/bin" "$dir/lib/kylinlist" "$dir/share/kylinlist/web/assets" "$dir/share/icons/hicolor/scalable/apps"
    for item in index.html assets/app.js assets/app.css; do
        printf 'offline fixture\n' > "$dir/share/kylinlist/web/$item"
    done
    cp -- "$here/transaction.sh" "$dir/bin/kylinlist-setup.sh"
    cp -- "$here/payload.sh" "$dir/bin/"
    identity "$version" "$arch" "$variant" > "$dir/share/kylinlist/install-info.json"
    printf 'fixture\n' > "$dir/qt.conf"
    printf 'fixture\n' > "$dir/share/icons/hicolor/scalable/apps/kylinlist.svg"
    printf '#!/bin/sh\nexit 1\n' > "$dir/安装麒麟清单"
    printf '#!/bin/sh\nexec "$(dirname "$0")/../lib/kylinlist/kylinlist" "$@"\n' > "$dir/bin/kylinlist"
    # shellcheck disable=SC2016
    printf '%s\n' '#!/bin/bash' 'set -eu' \
        '[[ $1 == --background && $2 == --smoke-test && $3 == --data-dir && $4 == "$HOME/data" ]]' \
        '[[ $HOME == */.kylinlist-stage.*/probe && $PWD == "$HOME" && -z ${KYLINLIST_DATA_DIR:-} ]]' \
        'mkdir -p "$4"; printf ok > "$4/kylinlist.db"' > "$dir/lib/kylinlist/kylinlist"
    chmod +x "$dir/安装麒麟清单" "$dir/bin/kylinlist" "$dir/lib/kylinlist/kylinlist"
    payload_manifest "$dir" > "$dir/.kylinlist-files"
}
transaction() { /bin/bash -p "$1/bin/kylinlist-setup.sh" "$2"; }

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
    rm -- "$wrong/share/kylinlist/web/$asset"
    payload_manifest "$wrong" > "$wrong/.kylinlist-files"
    reject '安装包不完整' transaction "$wrong" install
done
mkdir "$root"
reject '受管目录' transaction "$first" install
rmdir "$root"
ln -s -- "$KYLINLIST_DATA_DIR" "$root"
reject '路径不安全' transaction "$first" install
rm -- "$root"
ln -s -- "$KYLINLIST_DATA_DIR/settings.ini" "$menu"
reject '菜单不属于' transaction "$first" install
rm -- "$menu"
ln -s -- "$KYLINLIST_DATA_DIR" "$first/extra"
reject '安装包不完整' transaction "$first" install
rm -- "$first/extra"
[[ ! -e $root ]] || fail 'failed install published an entry'

transaction "$first" install
previous="$(readlink -- "$current")"
[[ $previous == versions/1.9.0-* && -x $current/bin/kylinlist ]] || fail 'wrong first entry'
expected="Exec=\"${current//%/%%}/bin/kylinlist\""
grep -Fxq "$expected" "$menu" || fail 'desktop Exec quoting'
grep -Fxq "Icon=$current/share/icons/hicolor/scalable/apps/kylinlist.svg" "$menu" || fail 'desktop Icon'
printf '%s\n' '[Desktop Entry]' 'X-KylinList-Managed=user-bundle' "$expected --background" > "$start"
cp -- "$menu" "$scratch/old-menu"
ln -sfnT -- "$KYLINLIST_DATA_DIR" "$current"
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
printf 'damaged' >> "$second/qt.conf"
reject '安装包不完整' transaction "$second" install
fixture "$second" 1.10.0
printf '#!/bin/sh\nexit 7\n' > "$second/lib/kylinlist/kylinlist"
payload_manifest "$second" > "$second/.kylinlist-files"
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
    old_executable="$root/$previous/lib/kylinlist/kylinlist"
    cp -- /bin/sleep "$old_executable"
    payload_manifest "$root/$previous" > "$root/$previous/.kylinlist-files"
    "$old_executable" 30 &
    running_pid=$!
    trap 'kill "$running_pid" 2>/dev/null || true; wait "$running_pid" 2>/dev/null || true' EXIT
    reject '仍在运行' transaction "$second" install
)
transaction "$second" install
[[ $(readlink -- "$current") == versions/1.10.0-* && -x $root/$previous/bin/kylinlist ]] || fail 'numeric upgrade or retention'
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

new_home '转义 $x "a" `b` \c'
transaction "$first" install
expected='Exec="'"$scratch"'/转义 \\$x \\"a\\" \\`b\\` \\\\c/用户 甲/.local/opt/kylinlist/current/bin/kylinlist"'
grep -Fxq "$expected" "$menu" || fail 'reserved Exec characters'
printf '%s\n' '[Desktop Entry]' 'X-KylinList-Managed=user-bundle' 'Exec=/usr/bin/kylinlist --background' > "$start"
printf 'other program' > "$menu"
transaction "$current" uninstall
[[ -f $start && $(<"$menu") == 'other program' ]] || fail 'removed an unrelated launcher'
check_data

new_home '默认用户目录'
unset XDG_DATA_HOME XDG_CONFIG_HOME
transaction "$first" install
[[ -f $HOME/.local/share/applications/KylinList-User.desktop ]] || fail 'default XDG menu directory'
mkdir -p "$HOME/.config/autostart"
ln -s -- "$KYLINLIST_DATA_DIR/settings.ini" "$HOME/.config/autostart/kylinlist-user.desktop"
transaction "$current" uninstall
[[ -L $HOME/.config/autostart/kylinlist-user.desktop ]] || fail 'uninstalled an unowned autostart link'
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
    x11=(timeout -k 3s 60s xvfb-run -a -s '-screen 0 1280x800x24')
    QT_DEBUG_PLUGINS=1 "${x11[@]}" "$dir/安装麒麟清单" --check-ui > "$scratch/gui.log" 2>&1 \
        || { tail -n 80 "$scratch/gui.log"; fail 'installer UI did not load'; }
    grep -E 'loaded library.*libqxcb\.so' "$scratch/gui.log" >/dev/null || fail 'installer did not load xcb'
    "${x11[@]}" /bin/bash -p "$dir/bin/kylinlist-setup.sh" install
    first_entry="$(readlink -- "$current")"
    grep -Fxq "Exec=\"$current/bin/kylinlist\"" "$menu" || fail 'wrong real-app menu'
    grep -Fq '"variant": "user-bundle"' "$current/share/kylinlist/install-info.json" || fail 'wrong installation identity'
    "${x11[@]}" "$current/bin/kylinlist" --background --smoke-test --data-dir "$scratch/app data"
    [[ -s "$scratch/app data/kylinlist.db" ]] || fail 'real application did not initialize SQLite'
    "${x11[@]}" /bin/bash -p "$dir/bin/kylinlist-setup.sh" install
    [[ $(readlink -- "$current") != "$first_entry" ]] || fail 'real reinstall did not switch versions'
    "${x11[@]}" "$current/安装麒麟清单" --check-ui
    transaction "$current" uninstall
    [[ ! -e $root && ! -e $menu ]] || fail 'real uninstall incomplete'
    check_data
    printf '==> Bundled Qt GUI, application startup, reinstall and uninstall passed\n'
fi
