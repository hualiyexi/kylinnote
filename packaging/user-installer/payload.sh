# Shared by build.sh and the installed transaction helper. No Debian tools are
# needed after packaging. Keep this compatible with Ubuntu 16.04's Bash 4.3.
version_pattern='(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)'

native_arch() {
    case "$(uname -m)" in
        x86_64) printf 'amd64\n';;
        aarch64) printf 'arm64\n';;
        *) return 1;;
    esac
}

identity() {
    # Keep the exact schema written by packaging/build-deb.sh.
    printf '{"product": "kylinlist", "platform": "linux", "version": "%s", "arch": "%s", "variant": "%s"}\n' \
        "$1" "$2" "$3"
}

regular_tree() {
    local invalid
    [[ -d "$1" && ! -L "$1" ]] || return 1
    invalid="$(find "$1" \( ! -type d ! -type f -o -type f -links +1 -o -perm /6000 \) -print -quit)" || return 1
    [[ -z "$invalid" ]]
}

payload_manifest() (
    # Recompute instead of feeding potentially external paths to sha256sum -c.
    # This also detects unexpected files (including extra Qt plugins).
    cd -- "$1" || exit 1
    export LC_ALL=C
    find . -type f ! -path './.kylinlist-files' -print0 | sort -z | xargs -0 -r sha256sum
)

# Old/new compatibility contract (build.sh, transaction.sh and test.sh rely on this):
# - check_payload proves the exact file set via .kylinlist-files: payload_manifest
#   hashes every regular file present and cmp -s compares the complete sorted list,
#   so adding or removing any file (including lib/kylinlist/kylinlist-updater) fails.
# - The fixed required lists below intentionally do NOT name kylinlist-updater:
#   pre-updater releases already installed on disk (under versions/*) must still pass
#   check_payload during later upgrades and uninstalls (transaction.sh checks every
#   retained release). New archives built by build.sh must ship
#   lib/kylinlist/kylinlist-updater (build-time and test.sh archive assertions), and
#   StandaloneUpdater additionally requires it in the incoming update payload before
#   invoking kylinlist-setup.sh. Thus old-installed -> new and new -> newer both work.
check_payload() {
    local dir="$1" item ext found
    regular_tree "$dir" || return 1
    for item in bin/kylinlist lib/kylinlist/kylinlist 安装麒麟清单; do
        [[ -f "$dir/$item" && -x "$dir/$item" ]] || return 1
    done
    for item in qt.conf bin/kylinlist-setup.sh bin/payload.sh share/kylinlist/install-info.json \
            share/kylinlist/web/index.html share/icons/hicolor/scalable/apps/kylinlist.svg .kylinlist-files; do
        [[ -f "$dir/$item" && -s "$dir/$item" ]] || return 1
    done
    for ext in js css; do
        found=no
        for item in "$dir/share/kylinlist/web/assets/"*."$ext"; do
            if [[ -f $item && -s $item ]]; then found=yes; break; fi
        done
        [[ $found == yes ]] || return 1
    done
    payload_manifest "$dir" | cmp -s - "$dir/.kylinlist-files"
}
