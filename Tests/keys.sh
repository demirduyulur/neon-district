#!/bin/bash
# Presses every key in the running game and checks what it does: WASD, mouse, O, M, B and Esc. Takes about
# half a minute and starts the game without packaging it. Run Tools/bench.sh once before, for the street.
set -u
if [ "$(uname -s)" != Darwin ]; then echo "Run this on the Mac you build and play on."; exit 2; fi
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/stage0/common.sh"

project="$root/NeonDistrict.uproject"
engine=$(newest_engine "$(json_value "$project" EngineAssociation)")
require_tools "$engine" Development
[ -f "$root/Content/Maps/TestStreet.umap" ] || die "There is no test street yet. Start this first: bash Tools/bench.sh --build-only"
limit_compile_jobs "$root" "$(job_limit)"
mkdir -p "$root/Saved/logs"
log="$root/Saved/logs/keys.log"

"$engine/Engine/Build/BatchFiles/Mac/Build.sh" NeonDistrictEditor Mac Development "-project=$project" -waitmutex >"$log" 2>&1 ||
  die "The game doesn't compile." "$(explain "$log")"
echo "Pressing keys. Leave the Mac alone for half a minute."
rm -f "$log"
run_for 120 false "$engine/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor" "$project" -game -unattended -nosplash \
  -NeonMinutes=0.05 "-ExecCmds=Automation RunTests NeonDistrict.Keys+NeonDistrict.Quit" "-abslog=$log" >/dev/null 2>&1
ended=$?
sed -n '/BeginEvents: NeonDistrict/,/EndEvents: NeonDistrict/s/.*LogAutomationController: /  /p' "$log" | grep -v 'Events: NeonDistrict'
grep -qaE 'Test Completed\. Result=\{Success\}.*NeonDistrict\.Keys' "$log" || die "The keys don't all work." "Full log: $log"
[ $ended -eq 0 ] || die "Esc doesn't quit the game." "Full log: $log"
echo "All keys work."
