#!/usr/bin/env bash
# Invoked by the Qt dialog or the isolated tests. Only the final rename makes a
# new program visible. No privileged writes, package manager or network access.
set -euo pipefail
umask 077
shopt -s nullglob dotglob
unset LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH
fail() { printf '%s\n' "$*" >&2; exit 1; }
[[ $# == 1 && ( $1 == install || $1 == uninstall ) ]] || fail '需要指定安装或卸载。'
[[ $EUID != 0 ]] || fail '请使用当前桌面用户运行，不要使用 root。'
for tool in readlink sha256sum cmp sort find xargs flock timeout stat; do
    command -v "$tool" >/dev/null || fail "缺少系统工具：$tool"
done
src="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
source "$src/bin/payload.sh"
arch="$(native_arch)" || fail '不支持此 CPU 架构。'

# Never resolve an installation, menu or autostart path through a symlink,
# writable shared directory or another user's tree. An XDG base may be outside
# HOME, but its nearest existing directory must still belong to the user.
safe_directory() {
    local dir="$1" parent="$1" owner mode
    [[ $dir == /* && $dir != / && $dir != *[[:cntrl:]]* && $(readlink -m -- "$dir") == "$dir" ]] \
        || fail "路径不安全，拒绝操作：$dir"
    case "$dir/" in
        /usr/*|/etc/*|/bin/*|/sbin/*|/lib/*|/boot/*|/proc/*|/sys/*|/dev/*) fail '拒绝使用系统目录。';;
    esac
    while [[ ! -d $parent ]]; do
        [[ ! -e $parent && ! -L $parent ]] || fail "路径不是目录：$parent"
        parent="${parent%/*}"; parent="${parent:-/}"
    done
    [[ -O $parent ]] || fail "目录不属于当前用户：$parent"
    while [[ $parent != / ]]; do
        read -r owner mode < <(stat -c '%u %a' -- "$parent")
        # Permit the sticky, root-owned /tmp ancestor used by isolated tests.
        (( (owner == EUID || owner == 0) && ((8#$mode & 0022) == 0 || (owner == 0 && (8#$mode & 01000))) )) \
            || fail "请使用仅由本人管理的目录：$parent"
        parent="${parent%/*}"; parent="${parent:-/}"
    done
}

[[ -n ${HOME:-} && -d $HOME ]] || fail '没有可用的用户主目录。'
# Both ':' and ';' delimit LD_LIBRARY_PATH; glibc also expands dynamic tokens.
case "$HOME" in
    *:*|*';'*|*'$ORIGIN'*|*'${ORIGIN}'*|*'$LIB'*|*'${LIB}'*|*'$PLATFORM'*|*'${PLATFORM}'*)
        fail '用户主目录含有动态库搜索路径的保留字符。';;
esac
opt="$HOME/.local/opt"
root="$opt/kylinlist"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
config="${XDG_CONFIG_HOME:-$HOME/.config}"
apps="${data%/}/applications"
menu="$apps/KylinList-User.desktop"
autostart="${config%/}/autostart/kylinlist-user.desktop"
safe_directory "$HOME"
safe_directory "$opt"
for dir in "$apps" "${autostart%/*}"; do
    [[ $dir != "$root" && $dir != "$root/"* ]] || fail '用户快捷方式目录不能位于安装目录中。'
    safe_directory "$dir"
done

# The desktop file format first unescapes a string and then parses Exec.
# Quote the whole argument, not the --uninstall / --background switch.
exec_arg() {
    local value="$1"
    value="${value//\\/\\\\}"
    value="${value//\"/\\\"}"
    value="${value//\$/\\\$}"
    value="${value//\`/\\\`}"
    value="${value//%/%%}"
    printf '"%s"' "${value//\\/\\\\}"
}
entry="$(exec_arg "$root/current/bin/kylinlist")"
# Legacy template (pre-rename brand 麒麟清单): kept verbatim for exact-match detection
# so upgrades from an older managed install refresh it, while hand-edited menus are
# never mistaken for managed files. Both templates hard-code the current $entry/$icon.
write_menu_legacy() {
    local icon="$root/current/share/icons/hicolor/scalable/apps/kylinlist.svg"
    printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Version=1.0' 'Name=KylinList (User)' \
        'Name[zh_CN]=麒麟清单（用户版）' 'X-KylinList-Managed=user-bundle' "Exec=$entry" \
        "Icon=${icon//\\/\\\\}" 'Terminal=false' 'Categories=Utility;Office;' 'StartupNotify=false' \
        'Actions=Uninstall;' '' '[Desktop Action Uninstall]' 'Name=Uninstall KylinList (User)' \
        'Name[zh_CN]=卸载麒麟清单（用户版）' "Exec=$(exec_arg "$root/current/安装麒麟清单") --uninstall"
}
write_menu() {
    local icon="$root/current/share/icons/hicolor/scalable/apps/kylinlist.svg"
    printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Version=1.0' 'Name=KylinList (User)' \
        'Name[zh_CN]=麒麟备忘录（用户版）' 'X-KylinList-Managed=user-bundle' "Exec=$entry" \
        "Icon=${icon//\\/\\\\}" 'Terminal=false' 'Categories=Utility;Office;' 'StartupNotify=false' \
        'Actions=Uninstall;' '' '[Desktop Action Uninstall]' 'Name=Uninstall KylinList (User)' \
        'Name[zh_CN]=卸载麒麟备忘录（用户版）' "Exec=$(exec_arg "$root/current/安装麒麟清单") --uninstall"
}
owned_file() { [[ -f $1 && -O $1 && ! -L $1 && $(stat -c %h -- "$1") == 1 ]]; }
managed_menu() {
    owned_file "$menu" || return 1
    write_menu | cmp -s - "$menu" || write_menu_legacy | cmp -s - "$menu"
}
managed_autostart() {
    local line group='' marker='' exec_line=''
    owned_file "$autostart" || return 1
    while IFS= read -r line || [[ -n $line ]]; do
        case $line in
            '[Desktop Entry]') [[ -z $group ]] || return 1; group=main;;
            '['*) group=other;;
            X-KylinList-Managed=*) [[ $group == main && -z $marker ]] || return 1; marker="$line";;
            Exec=*) [[ $group == main && -z $exec_line ]] || return 1; exec_line="$line";;
        esac
    done < "$autostart"
    [[ $marker == 'X-KylinList-Managed=user-bundle' && $exec_line == "Exec=$entry --background" ]]
}

version_of() {
    local info="$1/share/kylinlist/install-info.json" pattern='"version": "('"$version_pattern"')"' version
    [[ $(<"$info") =~ $pattern ]] || fail '无法识别安装版本。'
    version="${BASH_REMATCH[1]}"
    identity "$version" "$arch" user-bundle | cmp -s - "$info" || fail '产品、版本、架构或用户安装身份不匹配。'
    printf '%s\n' "$version"
}

check_stopped() {
    local process target
    for process in /proc/[0-9]*/exe; do
        if [[ $process -ef /usr/bin/kylinlist || $process -ef /usr/lib/kylinlist/kylinlist ]]; then
            fail '麒麟备忘录仍在运行。请先保存工作并从托盘退出，再重试。'
        fi
        # /proc resolves current to its versioned inode. Check every managed
        # release so an old process cannot disappear from the check after an
        # upgrade switches current. The suffix appears if a file was unlinked.
        target="$(readlink -- "$process" 2>/dev/null || true)"
        target="${target% (deleted)}"
        case $target in
            "$root"/versions/*/lib/kylinlist/kylinlist)
                fail '麒麟备忘录仍在运行。请先保存工作并从托盘退出，再重试。';;
        esac
    done
}

check_browser() {
    local browser desktop
    command -v xdg-open >/dev/null || fail '未找到 xdg-open，无法打开浏览器主界面。'
    for browser in chromium chromium-browser google-chrome google-chrome-stable kylin-browser firefox x-www-browser; do
        if command -v "$browser" >/dev/null; then return; fi
    done
    # Distro-specific browsers need not put their executable on PATH. Check
    # desktop registration without launching a browser or contacting a site.
    desktop="$(timeout 4s xdg-settings get default-web-browser 2>/dev/null || true)"
    if [[ $desktop != *.desktop ]]; then
        desktop="$(timeout 4s xdg-mime query default x-scheme-handler/http 2>/dev/null || true)"
    fi
    [[ $desktop == *.desktop && $desktop != */* ]] || fail '未检测到浏览器。请先配置可用的默认浏览器（建议 Chromium 78 以上）。'
}

# Validate the installed tree before updating or deleting anything. The only
# symlink we create is current, and it must name exactly one managed release.
marker='KylinList user-bundle v1'
previous=''
if [[ $1 == uninstall && ! -d $root ]]; then fail '未找到此用户的安装。'; fi
mkdir -p -- "$opt"
exec 9< "$opt"
flock -n 9 || fail '已有安装或卸载正在进行，请稍后重试。'
if [[ -e $root || -L $root ]]; then
    safe_directory "$root"
    [[ -d $root ]] && owned_file "$root/.kylinlist-managed" && \
        printf '%s\n' "$marker" | cmp -s - "$root/.kylinlist-managed" || fail '安装目录不是受管目录，未修改任何内容。'
    for existing in "$root"/*; do
        case "${existing##*/}" in .kylinlist-managed|current|versions) ;; *) fail "安装目录中有非程序文件：$existing";; esac
    done
    safe_directory "$root/versions"
    [[ -L $root/current && -d $root/versions ]] || fail '已有安装入口异常。'
    previous="$(readlink -- "$root/current")"
    [[ $previous =~ ^versions/$version_pattern-[a-zA-Z0-9]{8}$ && -d $root/$previous ]] || fail '已有安装入口指向非受管版本。'
    for release in "$root"/versions/*; do
        [[ -O $release && ${release##*/} =~ ^$version_pattern-[a-zA-Z0-9]{8}$ ]] && check_payload "$release" \
            || fail "受管版本中有未知或已改动的文件，已保留：$release"
        old_version="$(version_of "$release")"
        [[ ${release##*/} == "$old_version-"* ]] || fail '已有安装的目录名和版本不一致。'
    done
fi
check_stopped

work="$(mktemp -d "$opt/.kylinlist-stage.XXXXXXXX")"
menu_tmp=''
target=''
stage_id=''
cleanup() {
    # Handle failures and catchable signals, including an interruption between
    # the atomic rename and the next shell instruction. Never remove current.
    if [[ -n $target && $(readlink -- "$root/current" 2>/dev/null || true) != "$target" ]]; then
        if [[ -n $menu_tmp && $menu_tmp -ef $menu ]]; then rm -f -- "$menu"; fi
        if [[ -n $stage_id && -d $root/$target && $(stat -c %d:%i -- "$root/$target") == "$stage_id" ]]; then
            rm -rf -- "$root/$target"
        fi
    fi
    if [[ -n $menu_tmp ]]; then rm -f -- "$menu_tmp"; fi
    rm -rf -- "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

if [[ $1 == uninstall ]]; then
    [[ -n $previous ]] || fail '未找到此用户的安装。'
    # Only move the validated program tree. Neither the data directory nor any
    # application settings are ever part of this operation.
    if managed_menu && [[ ! -w $apps ]]; then fail '应用菜单目录不可写。'; fi
    if managed_autostart && [[ ! -w ${autostart%/*} ]]; then fail '自启动目录不可写。'; fi
    mv -T -- "$root" "$work/removed"
    if managed_menu; then rm -- "$menu"; fi
    if managed_autostart; then rm -- "$autostart"; fi
    exit 0
fi

check_browser
if [[ -e $menu || -L $menu ]]; then
    managed_menu || fail '同名应用菜单不属于此安装，已保留原文件。'
fi
check_payload "$src" || fail '安装包不完整、文件已改动或没有执行权限，请重新解压完整的安装包。'
version="$(version_of "$src")"
if [[ -n $previous ]]; then
    current_version="$(version_of "$root/$previous")"
    [[ $(printf '%s\n' "$current_version" "$version" | LC_ALL=C sort -V | tail -n 1) == "$version" ]] \
        || fail "已安装 $current_version，不允许覆盖为较旧的 $version。"
fi
required="$(du -sk -- "$src" | cut -f1)"
available="$(df -k --output=avail -- "$opt" | tail -n 1)"
(( available >= required + 16384 )) || fail '用户目录空间不足。请释放磁盘空间后重试。'

stage="$work/release"
mkdir -- "$stage"
cp -a -- "$src/." "$stage/"
chmod -R u=rwX,go= -- "$stage"
check_payload "$stage" && cmp -s -- "$stage/.kylinlist-files" "$src/.kylinlist-files" \
    || fail '暂存校验失败，请检查用户目录的可执行权限和磁盘空间。'

# Test the real wrapper, loader, platform plugin and SQLite before switching.
# The app's isolated smoke path never opens a real DB or registers autostart.
probe="$work/probe"
mkdir -m 0700 -- "$probe" "$probe/runtime" "$probe/tmp"
if ! (
    cd -- "$probe" || exit 1
    export XAUTHORITY="${XAUTHORITY:-$HOME/.Xauthority}" HOME="$probe" TMPDIR="$probe/tmp" \
        XDG_DATA_HOME="$probe/share" XDG_CONFIG_HOME="$probe/config" XDG_CACHE_HOME="$probe/cache" \
        XDG_STATE_HOME="$probe/state" XDG_RUNTIME_DIR="$probe/runtime" QT_QPA_PLATFORM=xcb
    unset KYLINLIST_DATA_DIR KYLINLIST_UPDATE_INSTALL_INFO_PATH KYLINLIST_UPDATE_FAKE_INSTALLER
    timeout -k 3s 35s "$stage/bin/kylinlist" --background --smoke-test --data-dir "$probe/data" 9<&-
) > "$work/probe.log" 2>&1 || [[ ! -s $probe/data/kylinlist.db ]]; then
    fail '新版本启动检查失败。请检查用户目录执行策略、图形环境和基础运行库。未切换原有安装。'
fi
check_stopped

target="versions/$version-${work##*.}"
ln -s -- "$target" "$work/current"
if [[ -n $previous ]]; then
    # Only remove this run's own directory on a failed commit.
    stage_id="$(stat -c %d:%i -- "$stage")"
    mv -nT -- "$stage" "$root/$target"
    [[ ! -d $stage ]] || fail '暂存目录冲突，请重试。'
else
    mkdir -p -- "$work/first/versions"
    printf '%s\n' "$marker" > "$work/first/.kylinlist-managed"
    mv -T -- "$stage" "$work/first/$target"
    mv -T -- "$work/current" "$work/first/current"
fi
if [[ ! -e $menu && ! -L $menu ]]; then
    mkdir -p -- "$apps"
    menu_tmp="$(mktemp "$apps/.kylinlist-menu.XXXXXXXX")"
    write_menu > "$menu_tmp"
    ln -T -- "$menu_tmp" "$menu" || fail '无法创建用户应用菜单。'
elif ! write_menu | cmp -s - "$menu"; then
    # 已确认命中旧模板（managed_menu 精确匹配过）：原子刷新为新品牌模板；
    # mv -Tf 替换目录项而非写入符号链接，手工改过的菜单在上面已被拒绝。
    managed_menu || fail '同名应用菜单不属于此安装，已保留原文件。'
    [[ -w $apps ]] || fail '应用菜单目录不可写。'
    menu_tmp="$(mktemp "$apps/.kylinlist-menu.XXXXXXXX")"
    write_menu > "$menu_tmp"
    mv -Tf -- "$menu_tmp" "$menu" || fail '无法更新用户应用菜单。'
    menu_tmp=''
fi
if [[ -n $previous ]]; then
    mv -Tf -- "$work/current" "$root/current"
    # Keep the previous working release, not an unbounded history.
    for release in "$root"/versions/*; do
        if [[ $release != "$root/$target" && $release != "$root/$previous" ]] && check_payload "$release"; then
            rm -rf -- "$release" || true
        fi
    done
else
    mv -nT -- "$work/first" "$root"
    [[ ! -d $work/first ]] || fail '安装目录已被占用。'
fi
