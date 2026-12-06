#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
app="$PWD/dist/SyncDesk.app"
mkdir -p "$app/Contents/MacOS"
dotnet publish ui/SyncDesk.csproj -c Release -r osx-arm64 --self-contained false -o "$app/Contents/MacOS" "$@"
cp scripts/Info.plist "$app/Contents/Info.plist"
codesign --force --deep --sign - "$app"

demo="$PWD/SyncDesk Demo.app/Contents"
mkdir -p "$demo/MacOS"
cp scripts/Info.plist "$demo/Info.plist"
plutil -replace CFBundleExecutable -string DemoLauncher "$demo/Info.plist"
plutil -replace CFBundleIdentifier -string edu.course.syncdesk.demo "$demo/Info.plist"
plutil -replace CFBundleName -string "SyncDesk Demo" "$demo/Info.plist"
plutil -insert LSUIElement -bool YES "$demo/Info.plist"
xcrun swiftc -O -module-cache-path "$PWD/build/swift-cache" scripts/DemoLauncher.swift -o "$demo/MacOS/DemoLauncher"
codesign --force --sign - "$PWD/SyncDesk Demo.app"
