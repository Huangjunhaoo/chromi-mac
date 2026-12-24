#!/bin/zsh
set -euo pipefail
if (( $# != 2 )); then
    echo 'Usage: ./run_panel.sh "/absolute/path/to/Chromi.component" "/absolute/output/directory"' >&2
    exit 64
fi
plugin="${1:A}"
out="${2:A}"
[[ -f "$plugin/Contents/Info.plist" ]] || { echo 'Missing Audio Unit bundle' >&2; exit 66; }
mkdir -p "$out"
cd "${0:A:h}"
work="$(mktemp -d /private/tmp/chromi-au-panel.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/home" "$work/tmp"
export HOME="$work/home" CFFIXED_USER_HOME="$work/home" TMPDIR="$work/tmp/"
export CLANG_MODULE_CACHE_PATH="$work/cache"
clang++ -arch arm64 -std=c++17 -mmacosx-version-min=13.0 -O2 -fobjc-arc -Wall -Wextra -Werror \
    Panel.mm -framework AudioToolbox -framework CoreAudio -framework Cocoa -o "$work/panel"
"$work/panel" "$plugin" "$out"
