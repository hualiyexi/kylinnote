#!/bin/sh
# Launch the system-Qt payload from a user-level installation. No bundled
# libraries or Qt plugins are present; the desktop's system Qt is used.
self="$0"
if command -v readlink >/dev/null 2>&1; then
    resolved="$(readlink -f -- "$self" 2>/dev/null || true)"
    [ -n "$resolved" ] && self="$resolved"
fi
bindir="$(CDPATH= cd -- "$(dirname -- "$self")" && pwd)" || exit 127
exec "$bindir/../lib/kylinmemo/kylinmemo" "$@"
