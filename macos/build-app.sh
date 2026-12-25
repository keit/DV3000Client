#!/bin/zsh
# Builds DV3K Client.app from the SwiftPM targets: a release build of
# DV3KClient wrapped in a bundle with Info.plist, the icon and the bundled
# DExtra_Hosts.txt, signed with the hardened runtime.
#
# Usage: macos/build-app.sh [--install]
#   --install  also copy the app to /Applications
#
# Signs with the first "Apple Development" or "Developer ID Application"
# identity in the keychain (macOS then remembers Microphone access across
# rebuilds), or ad hoc if there is none. Override with SIGN_IDENTITY=...
set -euo pipefail

cd "${0:A:h}/.."
root=$PWD
out="$root/.build/app"
app="$out/DV3K Client.app"
version=$(sed -n 's/^project(dv3000client VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
build=$(git rev-list --count HEAD 2>/dev/null || echo 1)

echo "==> swift build -c release (DV3KClient $version, build $build)"
swift build -c release --product DV3KClient
bin=$(swift build -c release --show-bin-path)

echo "==> assembling $app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$bin/DV3KClient" "$app/Contents/MacOS/"
sed -e "s/@VERSION@/$version/" -e "s/@BUILD@/$build/" macos/App/Info.plist > "$app/Contents/Info.plist"
cp data/DExtra_Hosts.txt "$app/Contents/Resources/"

# AppIcon.icns from the Linux app's PNGs (512@2x is the 1024 one).
iconset="$out/AppIcon.iconset"
rm -rf "$iconset"; mkdir -p "$iconset"
src=resources/icons/dv3kclient-1024.png
for size in 16 32 128 256 512; do
    sips -z $size $size "$src" --out "$iconset/icon_${size}x${size}.png" >/dev/null
    sips -z $((size * 2)) $((size * 2)) "$src" --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$iconset" -o "$app/Contents/Resources/AppIcon.icns"
rm -rf "$iconset"

identity=${SIGN_IDENTITY:-$(security find-identity -v -p codesigning 2>/dev/null |
    grep -oE '"(Developer ID Application|Apple Development): [^"]*"' | tr -d '"' | head -1)}
identity=${identity:--}
echo "==> signing as ${identity/#-/ad hoc}"
codesign --force --options runtime --timestamp=none \
    --entitlements macos/App/DV3KClient.entitlements --sign "$identity" "$app"
codesign --verify --strict "$app"

if [[ ${1:-} == --install ]]; then
    echo "==> installing to /Applications"
    rm -rf "/Applications/DV3K Client.app"
    cp -R "$app" /Applications/
    app="/Applications/DV3K Client.app"
fi
echo "Built: $app"
