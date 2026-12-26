#!/usr/bin/env bash
# Adds the built mod to the official Dusklight iOS app.
set -euo pipefail
VER=v2.0.3
ID=local.light_sword_toggle
ROOT=$PWD
W=$ROOT/ipa-work
rm -rf "$W"; mkdir -p "$W/app" "$W/mod" "$ROOT/out"

curl -fsSL -o "$W/official.ipa" \
  "https://github.com/TwilitRealm/dusklight/releases/download/$VER/Dusklight-$VER-ios-arm64.ipa"
gh release download v1.3.6 --repo encounter/symgen \
  --pattern '*macos*arm64*' --output "$W/symgen"
echo "6b836f4fd7e57fc198ca6bfb3e0161504c98f2be2622819849bfc3f265edf4af  $W/symgen" | shasum -a 256 -c -
chmod +x "$W/symgen"

unzip -q "$W/official.ipa" -d "$W/app"
unzip -q build/mods/light_sword_toggle.dusk -d "$W/mod"
APP="$W/app/Payload/Dusklight.app"
mkdir -p "$APP/mods/$ID"
cp "$W/mod/mod.json" "$APP/mods/$ID/"
cp "$W/mod/lib/ios-arm64/mod.so" "$APP/Frameworks/$ID.so"
"$W/symgen" prepatch --binary "$APP/Dusklight" "$APP"/Frameworks/*.so

# Placeholder signature; iloader / AltStore sign again with your Apple ID.
codesign --force --sign - "$APP/Frameworks/$ID.so"
codesign --force --sign - --preserve-metadata=entitlements "$APP"
(cd "$W/app" && zip -qry "$ROOT/out/Dusklight-$VER-LightSwordToggle.ipa" Payload)
cp build/mods/light_sword_toggle.dusk out/