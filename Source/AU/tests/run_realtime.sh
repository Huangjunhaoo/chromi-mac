#!/bin/zsh
set -euo pipefail
cd "${0:A:h}"
work="$(mktemp -d /private/tmp/chromi-au-realtime.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/home" "$work/tmp"
export HOME="$work/home" CFFIXED_USER_HOME="$work/home" TMPDIR="$work/tmp/" CLANG_MODULE_CACHE_PATH="$work/cache"
clang++ -std=c++20 -O2 -fobjc-arc -Wall -Wextra -Werror Realtime.mm -framework Foundation -o "$work/test"
"$work/test" --global
