#!/bin/zsh
set -euo pipefail
unsetopt BG_NICE
cd "${0:A:h}"
dest="${1:-$PWD/Chromi.component}"
[[ "$dest" = /*.component && ! -e "$dest" ]] || { echo 'Use a new absolute .component path' >&2; exit 1; }
obj=$(mktemp -d "${TMPDIR:-/private/tmp}/cs-au.XXXXXX")
flags=(-std=c++20 -arch arm64 -mmacosx-version-min=13.0 -fvisibility=hidden -fvisibility-inlines-hidden -O3 -DNDEBUG -DAUSDK_NO_LOGGING -Ivendor -I../Standalone)
typeset -a pids=()
for file in vendor/AudioUnitSDK/*.cpp; do
    clang++ $flags -c "$file" -o "$obj/${file:t:r}.o" &
    pids+=($!)
    if (( ${#pids} >= 4 )); then
        for j in $pids; do wait $j; done
        pids=()
    fi
done
for j in $pids; do wait $j; done
for file in Unit.mm Editor.mm; do
    clang++ $flags -fobjc-arc -Wall -Wextra -Werror -c "$file" -o "$obj/${file:t:r}.o"
done
clang++ -arch arm64 -mmacosx-version-min=13.0 -bundle -Wl,-dead_strip "$obj"/*.o \
    -framework AudioUnit -framework AudioToolbox -framework CoreAudio -framework CoreMIDI \
    -framework Cocoa -framework CoreFoundation -o "$obj/ChromiAU"
plutil -lint Info.plist
mkdir -p "$dest/Contents/MacOS" "$dest/Contents/Resources"
cp "$obj/ChromiAU" "$dest/Contents/MacOS/"
cp Info.plist "$dest/Contents/"
cp vendor/AudioUnitSDK/{LICENSE.txt,'JUCE CHANGES.txt'} "$dest/Contents/Resources/"
codesign -s - --timestamp=none "$dest"
codesign --verify --strict --verbose=2 "$dest"
file "$dest/Contents/MacOS/ChromiAU"
