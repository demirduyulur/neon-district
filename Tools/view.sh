#!/bin/bash
# Takes pictures of a map without opening a window or packaging the game.
#   Tools/view.sh /Game/Maps/District OUTPUT_FOLDER "name x y z pitch yaw [field of view]" ...
# Positions are in cm, angles in degrees (yaw 0 looks north, 90 east). Extra options for the game go into VIEW_OPTIONS.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
engine="${UNREAL:-/Users/Shared/Epic Games/UE_5.8}"
map=$1 out=$2; shift 2
mkdir -p "$out"; out=$(cd "$out" && pwd)
printf '%s\n' "$@" >"$out/views.txt"
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
${VIEW_WRAPPER:-} "$engine/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor" "$here/NeonDistrict.uproject" "$map" -game -RenderOffscreen -windowed -ResX=1920 -ResY=1080 -NeonMode=1080p "-NeonViews=$out/views.txt" "-NeonViewsOut=$out" ${VIEW_OPTIONS:-} -unattended -nocrashreports -ddc=InstalledNoZenLocalFallback -nosplash -nosound -stdout -FullStdOutLogOutput "-abslog=$out/view.log" >"$out/view.out" 2>&1 || true
grep -a '^NEON_VIEWS ' "$out/view.out" || { echo "No pictures. See $out/view.log"; grep -aE "Error|Fatal|Assert" "$out/view.log" | tail -8 | cut -c1-300; exit 1; }
