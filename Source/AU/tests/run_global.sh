#!/bin/zsh
set -euo pipefail
if (( $# != 1 )); then
    echo 'Usage: ./run_global.sh "/absolute/path/to/Chromi.component"' >&2
    exit 64
fi
plugin="${1:A}"
[[ -f "$plugin/Contents/Info.plist" ]] || { echo 'Missing Audio Unit bundle' >&2; exit 66; }
cd "${0:A:h}"
work="$(mktemp -d /private/tmp/chromi-au-global.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/home" "$work/tmp"
export HOME="$work/home" CFFIXED_USER_HOME="$work/home" TMPDIR="$work/tmp/"
export CLANG_MODULE_CACHE_PATH="$work/cache"
awk '/^static void parameterList\(Unit& u\)/{exit} {print}' Host.mm > "$work/global.mm"
cat Global.mm >> "$work/global.mm"
clang++ -arch arm64 -std=c++17 -mmacosx-version-min=13.0 -O2 -fobjc-arc -Wall -Wextra -Werror \
    -I"$PWD" "$work/global.mm" -framework AudioToolbox -framework CoreAudio -framework Foundation -o "$work/global"
if [[ "${COMPILE_ONLY:-0}" = 1 ]]; then exit 0; fi
for stage in seed observe reopen interrupted damaged; do
    "$work/global" "$plugin" "$HOME" "$stage"
done
echo '{"status":"PASS","pc":[0,127],"headlessCrossProcess":true,"projectIsolation":true,"legacyConflict":true,"rename":true,"staleRejected":true,"corruptPreserved":true,"missingFileProtected":true,"recovered":true}'
