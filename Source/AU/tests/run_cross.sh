#!/bin/zsh
set -euo pipefail
(( $# == 2 )) || exit 64
root="${0:A:h}"
from="$(plutil -extract CFBundleShortVersionString raw -o - "$1/AU/Info.plist")"
case "$from" in
    1.6.9) bound=1 ;;
    1.6.11) bound=0 ;;
    *) echo "Unsupported old Chromi version: $from" >&2; exit 64 ;;
esac
work="$(mktemp -d /private/tmp/chromi-au-cross.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/home" "$work/tmp"
export HOME="$work/home" CFFIXED_USER_HOME="$work/home" TMPDIR="$work/tmp/" CLANG_MODULE_CACHE_PATH="$work/cache"
unset CHROMI_INSTALLED
compile_one() {
    local tests="$1/AU/tests"
    local source="$work/cross$2.mm"
    awk '/^static void parameterList\(Unit& u\)/{exit} {print}' "$tests/Host.mm" > "$source"
    cat "$root/cross.mm" >> "$source"
    clang++ -arch arm64 -std=c++17 -mmacosx-version-min=13.0 -O2 -fobjc-arc -Wall -Wextra -Werror -I"$tests" \
        -DOLD_AU="$2" -DLEGACY_BOUND="$bound" -DOLD_VERSION="\"$from\"" "$source" \
        -framework AudioToolbox -framework CoreAudio -framework Foundation -o "$work/cross$2"
}
compile_one "$1" 1
compile_one "$2" 0
if [[ "${COMPILE_ONLY:-0}" = 1 ]]; then exit 0; fi
"$work/cross1" "${1:A}/AU/Chromi.component" "$work/fixture.plist"
"$work/cross0" "${2:A}/AU/Chromi.component" "$work/fixture.plist"
