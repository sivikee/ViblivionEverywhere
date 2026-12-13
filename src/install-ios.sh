#!/bin/sh
# Install to iPhone or iPad (macOS, with Xcode): signs viblivion's iOS app with the player's own development
# identity and a provisioning profile that covers the connected device, installs it over USB, and copies the game
# into it; when the game is already on the device (an earlier install), it installs only the app and prints "KEPT: ".
# Built into the launcher (CMakeLists.txt) and run by Net.cpp, which reads "STAGE: " lines as progress and the last
# other line as the error.
#   install-ios.sh --app Oblivion.app --game GAME_FOLDER [--plugins Plugins.txt] [--device UDID]
#   install-ios.sh --devices                                the connected devices, as "DEVICE: UDID NAME" lines
#   install-ios.sh [--device UDID] --pull-saves DIR | --push-saves DIR      Sync my saves: the app's saves into DIR, or DIR's into
#                                                           the app (exit 3: no device, 4: the app isn't on it)
set -e
APP= GAME= PLUGINS= DEVICE= PULL= PUSH= LIST=
BUNDLE_ID=io.github.viblivion
SAVES="Documents/My Games/Oblivion/Saves"
while [ $# -gt 0 ]; do
    case $1 in
    --devices) LIST=1 ;;
    --pull-saves) PULL=$2; shift ;;
    --push-saves) PUSH=$2; shift ;;
    --app) APP=$2; shift ;;
    --game) GAME=$2; shift ;;
    --plugins) PLUGINS=$2; shift ;;
    --device) DEVICE=$2; shift ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
fail() { echo "$*" >&2; exit 1; }
xcrun --find devicectl >/dev/null 2>&1 ||
    fail "Install to iPhone needs Xcode (free in the App Store). Open it once, and sign in with your Apple ID in its settings (Accounts)."
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT INT TERM

echo "STAGE: Looking for your iPhone or iPad..."
if [ -z "$DEVICE" ]; then
    xcrun devicectl list devices --json-output "$W/devices.json" >/dev/null 2>&1 || fail "Xcode couldn't list devices."
    /usr/bin/python3 -I -c '
import json, sys
for d in json.load(open(sys.argv[1]))["result"]["devices"]:
    p, c = d.get("hardwareProperties", {}), d.get("connectionProperties", {})
    if p.get("reality") == "physical" and c.get("pairingState") == "paired" and c.get("tunnelState") != "unavailable":
        print(p["udid"], d.get("deviceProperties", {}).get("name", "iPhone or iPad"))' "$W/devices.json" >"$W/found.txt"
    if [ -n "$LIST" ]; then
        sed 's/^/DEVICE: /' "$W/found.txt"
        exit 0
    fi
    DEVICE=$(head -n1 "$W/found.txt" | cut -d' ' -f1)
    if [ -z "$DEVICE" ]; then
        [ -n "$PULL$PUSH" ] && exit 3
        fail "No iPhone or iPad is connected. Connect it with a cable, unlock it and tap Trust; the first time, also turn on Developer Mode (Settings, Privacy & Security)."
    fi
fi

if [ -n "$PULL" ]; then
    echo "STAGE: Reading the saves on your iPhone or iPad..."
    if ! xcrun devicectl device info files --device "$DEVICE" --domain-type appDataContainer \
            --domain-identifier "$BUNDLE_ID" --subdirectory Documents >"$W/list.txt" 2>&1; then
        grep -qiE "not installed|no such|could not find|invalid.*identifier" "$W/list.txt" && exit 4
        fail "Couldn't read Oblivion's files on your device: $(grep -m1 -iE 'error|failed|unlock' "$W/list.txt" | sed 's/^ *//')"
    fi
    mkdir -p "$PULL"
    grep -q "My Games/Oblivion/Saves" "$W/list.txt" || exit 0   # no saves there yet
    xcrun devicectl device copy from --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE_ID" \
        --source "$SAVES" --destination "$PULL" >"$W/copy.log" 2>&1 ||
        fail "Copying the saves from your device failed: $(grep -m1 -iE 'error|failed|unlock' "$W/copy.log" | sed 's/^ *//')"
    exit 0
fi
if [ -n "$PUSH" ]; then
    echo "STAGE: Copying saves to your iPhone or iPad..."
    for f in "$PUSH"/*; do
        [ -f "$f" ] || continue
        xcrun devicectl device copy to --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE_ID" \
            --source "$f" --destination "$SAVES/$(basename "$f")" >"$W/copy.log" 2>&1 ||
            fail "Copying $(basename "$f") to your device failed: $(grep -m1 -iE 'error|failed|space|unlock' "$W/copy.log" | sed 's/^ *//')"
    done
    exit 0
fi
IDENTITY=$(security find-identity -v -p codesigning | awk '/[0-9]+\) [0-9A-F]{40}/ {print $2; exit}')
[ -n "$IDENTITY" ] || fail "No signing certificate on this Mac. Sign in to Xcode with your Apple ID (Settings, Accounts) and let it make one."
BUNDLE_ID=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Info.plist")

echo "STAGE: Signing Oblivion for your device..."
PROFILE=$(/usr/bin/python3 -I - "$BUNDLE_ID" "$DEVICE" "$IDENTITY" <<'PY'
import datetime, glob, hashlib, os, plistlib, subprocess, sys
bundle, device, identity = sys.argv[1:]
paths = glob.glob(os.path.expanduser('~/Library/Developer/Xcode/UserData/Provisioning Profiles/*.mobileprovision')) + \
    glob.glob(os.path.expanduser('~/Library/MobileDevice/Provisioning Profiles/*.mobileprovision'))
best = None
for p in paths:
    try:
        d = plistlib.loads(subprocess.run(['security', 'cms', '-D', '-i', p], capture_output=True, check=True).stdout)
    except Exception:
        continue
    app_id = d['Entitlements']['application-identifier'].split('.', 1)[1]
    if not (app_id == bundle or (app_id.endswith('*') and bundle.startswith(app_id[:-1]))):
        continue
    if device not in d.get('ProvisionedDevices', []) and not d.get('ProvisionsAllDevices'):
        continue
    if identity.upper() not in [hashlib.sha1(c).hexdigest().upper() for c in d['DeveloperCertificates']]:
        continue
    if d['ExpirationDate'] < datetime.datetime.now():
        continue
    if not best or d['ExpirationDate'] > best[1]['ExpirationDate']:
        best = (p, d)
if best:
    print(best[0])
PY
)
[ -n "$PROFILE" ] || fail "No provisioning profile lets this Mac install $BUNDLE_ID on your device. In Xcode, make a new iOS app with the bundle identifier $BUNDLE_ID, pick your Apple ID's team, and run it on the device once; then try again."
security cms -D -i "$PROFILE" > "$W/profile.plist"
TEAM=$(/usr/libexec/PlistBuddy -c 'Print :TeamIdentifier:0' "$W/profile.plist")
A="$W/Oblivion.app"
cp -R "$APP" "$A"
cp "$PROFILE" "$A/embedded.mobileprovision"
cat > "$W/entitlements.plist" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>application-identifier</key><string>$TEAM.$BUNDLE_ID</string>
  <key>com.apple.developer.team-identifier</key><string>$TEAM</string>
  <key>get-task-allow</key><true/>
</dict></plist>
PL
for f in "$A"/Frameworks/*.framework; do
    [ -d "$f" ] && codesign --force --sign "$IDENTITY" --timestamp=none "$f" >/dev/null 2>&1
done
codesign --force --sign "$IDENTITY" --timestamp=none --entitlements "$W/entitlements.plist" "$A" >/dev/null 2>&1 ||
    fail "Signing failed. Is your Mac's keychain unlocked?"

echo "STAGE: Installing on your device..."
xcrun devicectl device install app --device "$DEVICE" "$A" >"$W/install.log" 2>&1 ||
    fail "Installing failed: $(grep -m1 -iE 'error|failed|unlock|developer mode' "$W/install.log" | sed 's/^ *//')"

copy() {
    xcrun devicectl device copy to --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE_ID" \
        --source "$1" --destination "Documents/$2" >"$W/copy.log" 2>&1 ||
        fail "Copying $2 failed: $(grep -m1 -iE 'error|failed|space|unlock' "$W/copy.log" | sed 's/^ *//')"
}
# An update: the game is there from an earlier install (installing keeps the app's files), so only the app changes,
# with the load order set here (Data Files) and the files at Data's top (mods: .esp, .esm, .bsa) the device hasn't.
if xcrun devicectl device info files --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE_ID" \
        --subdirectory Documents/Data >"$W/data.txt" 2>&1 && grep -qi "Oblivion.esm" "$W/data.txt"; then
    for f in "$GAME"/Data/*; do
        [ -f "$f" ] || continue
        n=$(basename "$f")
        grep -qiF -- "$n" "$W/data.txt" && continue
        echo "STAGE: Copying $n to your device..."
        copy "$f" "Data/$n"
    done
    [ -n "$PLUGINS" ] && [ -f "$PLUGINS" ] && copy "$PLUGINS" Local/Oblivion/Plugins.txt
    echo "KEPT: the game files already on the device"
    echo "STAGE: Done"
    exit 0
fi
echo "STAGE: Copying the game ($(du -sh "$GAME/Data" | cut -f1 | tr -d ' ')) to your device..."
copy "$GAME/Data" Data
[ -f "$GAME/Oblivion_default.ini" ] && copy "$GAME/Oblivion_default.ini" Oblivion_default.ini
[ -n "$PLUGINS" ] && [ -f "$PLUGINS" ] && copy "$PLUGINS" Local/Oblivion/Plugins.txt
echo "STAGE: Done"
