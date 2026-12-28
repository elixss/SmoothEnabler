#!/bin/bash
# build.sh <TEAM_ID> [device UDID ...]: builds, signs and installs.
set -euo pipefail
cd "$(dirname "$0")/.."
team="$1"; shift
xcodegen generate -q
xcodebuild -project SmoothEnabler.xcodeproj -scheme SmoothEnabler -configuration Release \
  -destination generic/platform=iOS -derivedDataPath DerivedData ONLY_ACTIVE_ARCH=NO \
  -allowProvisioningUpdates DEVELOPMENT_TEAM="$team" CODE_SIGN_IDENTITY="Apple Development" \
  build > build.log 2>&1 || { grep -E "error:" build.log; exit 1; }
app=DerivedData/Build/Products/Release-iphoneos/SmoothEnabler.app
# iOS gives an app the whole iPhone Duo display from SDK 27.1 on; Xcode 27.0
# links 27.0. Stamp it and sign again with the same identity.
certs="$(mktemp -d)"; codesign -d --extract-certificates="$certs/c" "$app" 2>/dev/null
identity="$(shasum "$certs/c0" | cut -d' ' -f1)"; rm -r "$certs"
xcrun vtool -set-build-version ios 26.0 27.1 -replace -output "$app/SmoothEnabler" "$app/SmoothEnabler"
codesign -f -s "$identity" --preserve-metadata=identifier,entitlements "$app"
codesign --verify --strict "$app"
for device in "$@"; do xcrun devicectl device install app --device "$device" "$app" | grep bundleID; done
echo "$PWD/$app"
