#!/bin/zsh
set -euo pipefail
cd "${0:A:h}"
dest="${1:-$PWD/Chromi.app}"
if [[ -e "$dest" || "$dest" != /*.app ]]; then
    echo '请指定尚不存在的绝对 .app 路径。' >&2
    exit 1
fi
mkdir -p "$dest/Contents/MacOS" "$dest/Contents/Resources"
cp Info.plist "$dest/Contents/Info.plist"
cp Chromi.icns "$dest/Contents/Resources/"
clang++ -std=c++20 -arch arm64 -mmacosx-version-min=13.0 -fobjc-arc -Wall -Wextra -Werror -O3 \
  Main.mm midi.mm duplex.mm -framework Cocoa -framework CoreMIDI -framework CoreFoundation \
  -framework CoreAudio -framework AVFoundation -o "$dest/Contents/MacOS/Chromi"
plutil -lint "$dest/Contents/Info.plist"
codesign -s - --timestamp=none --identifier local.shelter.chromi.standalone "$dest"
codesign --verify --deep --strict --verbose=2 "$dest"
file "$dest/Contents/MacOS/Chromi"
