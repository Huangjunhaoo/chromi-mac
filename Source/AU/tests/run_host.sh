#!/bin/zsh
set -euo pipefail
if (( $# != 1 )); then
    echo 'Usage: ./run_host.sh "/absolute/path/to/Chromi.component"' >&2
    exit 64
fi
plugin="${1:A}"
[[ -f "$plugin/Contents/Info.plist" ]] || { echo 'Missing Audio Unit bundle' >&2; exit 66; }
cd "${0:A:h}"
work="$(mktemp -d /private/tmp/chromi-au-host.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/home" "$work/tmp"
export HOME="$work/home" CFFIXED_USER_HOME="$work/home" TMPDIR="$work/tmp/"
export CLANG_MODULE_CACHE_PATH="$work/cache"
clang++ -arch arm64 -std=c++17 -mmacosx-version-min=13.0 -O3 -fobjc-arc -Wall -Wextra -Werror \
    Host.mm -framework AudioToolbox -framework CoreAudio -framework Foundation -o "$work/host"
"$work/host" "$plugin"
