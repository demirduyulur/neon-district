# Shared helpers for the scripts in stage0 and Tools. Written for the bash 3.2 that macOS ships.

die() { # reason, advice
  echo; echo "STOPPED: $1"; if [ -n "${2:-}" ]; then echo "$2"; fi
  if [ -f "${result:-}" ]; then printf '\nSTOPPED: %s\n' "$1" >>"$result"; fi
  exit 1
}

# A new Xcode isn't used until somebody selects it with a password. This selects it for these scripts only.
selected_xcode=$(xcode-select -p 2>/dev/null)
full_xcode=/Applications/Xcode.app/Contents/Developer
case $selected_xcode in
  '' | */CommandLineTools) if [ -d "$full_xcode" ]; then export DEVELOPER_DIR="$full_xcode"; fi ;;
esac

# True if dotted version $1 is at least $2, e.g. ver_ge 27.2 26.1.1
ver_ge() {
  awk -v a="$1" -v b="$2" 'BEGIN {
    n = split(a, x, "."); m = split(b, y, "."); if (m > n) n = m
    for (i = 1; i <= n; i++) {
      if (x[i] + 0 > y[i] + 0) exit 0
      if (x[i] + 0 < y[i] + 0) exit 1
    }
    exit 0
  }'
}

# Value of a "Key": "value" or "Key": 5 line in a small JSON file.
json_value() { # file, key
  sed -n 's/^[[:space:]]*"'"$2"'"[[:space:]]*:[[:space:]]*"\{0,1\}\([^",]*\).*/\1/p' "$1" 2>/dev/null | head -1 | tr -d ' \r'
}

# Root folder of every Unreal Engine on this Mac, one per line. $1 is an optional extra folder.
find_engines() {
  {
    for d in "${1:-}" "${UE_ROOT:-}" "/Users/Shared/Epic Games"/UE_* /Users/Shared/EpicGames/UE_* \
             /Users/Shared/UnrealEngine/* "$HOME"/UnrealEngine*; do
      if [ -n "$d" ]; then printf '%s\n' "${d%/}"; fi
    done
    mdfind "kMDItemFSName == 'UnrealEditor.app'" 2>/dev/null | sed -n 's|/Engine/Binaries/Mac/UnrealEditor\.app$||p'
  } | sort -u | while IFS= read -r d; do
    if [ -f "$d/Engine/Build/Build.version" ]; then printf '%s\n' "$d"; fi
  done
}

engine_version() { # engine folder -> 5.9.0
  local f="$1/Engine/Build/Build.version"
  printf '%s.%s.%s\n' "$(json_value "$f" MajorVersion)" "$(json_value "$f" MinorVersion)" "$(json_value "$f" PatchVersion)"
}

# Folder of the newest Unreal Engine on this Mac. If $1 is a version such as 5.8, only that version counts.
newest_engine() {
  find_engines "" | while IFS= read -r d; do
    case "$(engine_version "$d")." in "${1:+$1.}"*) printf '%s\t%s\n' "$(engine_version "$d")" "$d" ;; esac
  done | sort -t. -k1,1n -k2,2n -k3,3n | tail -1 | cut -f2-
}

engine_kind() { # engine folder -> launcher | source
  if [ -f "$1/Engine/Build/InstalledBuild.txt" ]; then echo launcher; else echo source; fi
}

# True if the engine can package a Mac game in configuration $2. A source engine can build all of them;
# a launcher engine only has the ones it lists in its own config, or ships a .target file for.
engine_has_config() {
  [ "$(engine_kind "$1")" = source ] && return 0
  grep -s 'InstalledPlatformConfigurations=' "$1/Engine/Config/BaseEngine.ini" | grep 'PlatformName="Mac"' |
    grep 'PlatformType="Game"' | grep -q "Configuration=\"$2\"" && return 0
  if [ "$2" = Development ]; then
    [ -f "$1/Engine/Binaries/Mac/UnrealGame.target" ]
  else
    [ -f "$1/Engine/Binaries/Mac/UnrealGame-Mac-$2.target" ]
  fi
}

# Version of the selected full Xcode, or nothing. Never calls Apple's shims on a Mac without developer
# tools, because that would pop up Apple's installer.
xcode_version() {
  xcode-select -p >/dev/null 2>&1 || return 0
  xcodebuild -version 2>/dev/null | awk '/^Xcode/ { print $2; exit }'
}

mem_gb() { echo $(( $(sysctl -n hw.memsize) / 1073741824 )); }

# These two read the output of: system_profiler SPDisplaysDataType
screen_width() { sed -n 's/.*Resolution: *\([0-9]*\) x .*/\1/p' | sort -rn | head -1; } # the widest screen, in pixels
screen_rates() { sed -n 's/.*@ *\([0-9.]*\) *Hz.*/\1/p'; }                              # every screen's refresh rate

# --- Building and running, for prove.sh and Tools/bench.sh

# Stops unless this Mac can package every configuration in $2 with the engine in folder $1.
require_tools() {
  local c
  if [ ! -f "$1/Engine/Build/Build.version" ]; then die "No Unreal Engine found. Run stage0/check.sh first."; fi
  [ -n "$(xcode_version)" ] || die "Full Xcode isn't selected. Run stage0/check.sh first."
  xcrun metal --version >/dev/null 2>&1 || die "The Metal Toolchain is missing. Run stage0/check.sh first."
  for c in $2; do engine_has_config "$1" "$c" || die "This engine can't package $c for Mac."; done
}

require_unsynced() { # folder, what to do about it
  case "$1/" in
    "$HOME/Desktop/"* | "$HOME/Documents/"* | "$HOME/Library/Mobile Documents/"*)
      die "$1 can be synced by iCloud, which breaks code signing." "$2" ;;
  esac
}

# Parallel compile and shader jobs that suit this Mac: 1.5 GB each, with 6 GB left for macOS
job_limit() {
  local jobs=$((($(mem_gb) - 6) * 2 / 3)) cpus
  cpus=$(sysctl -n hw.physicalcpu)
  if [ "$jobs" -gt "$cpus" ]; then jobs=$cpus; fi
  if [ "$jobs" -lt 1 ]; then jobs=1; fi
  echo "$jobs"
}

limit_compile_jobs() { # project folder, jobs
  mkdir -p "$1/Saved/UnrealBuildTool"
  cat >"$1/Saved/UnrealBuildTool/BuildConfiguration.xml" <<XML
<?xml version="1.0" encoding="utf-8" ?>
<Configuration xmlns="https://www.unrealengine.com/BuildConfiguration">
  <BuildConfiguration>
    <MaxParallelActions>$2</MaxParallelActions>
  </BuildConfiguration>
</Configuration>
XML
}

say() { echo "$1" | tee -a "$result"; } # the script sets $result to its result file
took() { local s=$(($(date +%s) - $1)); printf '%dm %02ds' $((s / 60)) $((s % 60)); }

explain() { # log file: turn a known failure into plain words
  if grep -q 'No space left on device' "$1"; then echo "The disk is full."
  elif grep -q 'detritus not allowed' "$1"; then echo "Code signing choked on file attributes. Usual cause: a synced folder."
  elif grep -q 'Bad file descriptor' "$1"; then
    echo "This is the Xcode 27 packaging bug (UE-396802). Your code compiled. Epic's 5.8.4 notes list a fix."
  elif grep -q 'Failed to finalize the \.app' "$1"; then
    echo "Your code compiled, but Xcode couldn't finish the app:"
    grep -aE '(error|Error):' "$1" | head -5
  elif grep -q 'missing Metal Toolchain' "$1"; then echo "Shaders can't compile without: xcodebuild -downloadComponent MetalToolchain"
  elif grep -q 'with this engine distribution' "$1"; then echo "This launcher engine can't build that configuration."
  elif grep -q 'LogPython: Error' "$1"; then grep -a 'LogPython: Error' "$1" | tail -3
  else grep -aE '(error|Error):' "$1" | head -5; fi
  echo "Full log: $1"
}

step() { # label, log file, command...
  local label=$1 log=$2 start; shift 2
  start=$(date +%s)
  printf '%s...\n' "$label"
  if "$@" >"$log" 2>&1; then say "  ok    $label ($(took "$start"))"
  else say "  FAIL  $label ($(took "$start"))"; die "$label failed." "$(explain "$log")"; fi
}

# Programs that have to end with the script, also after Ctrl-C
program='' helper=''
trap 'kill $helper 2>/dev/null; kill -9 $program 2>/dev/null' EXIT
trap 'die "This script was stopped from outside, for example with Ctrl-C."' INT TERM HUP

# Runs a program until it quits, for $1 seconds at most. Once the command $2 succeeds, the program is
# done and gets 30 more seconds to quit.
run_for() { # seconds, command, program, options...
  local left=$1 limit=$1 finished=$2; shift 2
  "$@" &
  program=$!
  while kill -0 "$program" 2>/dev/null; do
    if $finished && [ "$left" -gt 30 ]; then left=30; fi
    if [ "$left" -le 0 ]; then
      kill -9 "$program"; wait "$program" 2>/dev/null; program=''
      if $finished; then return 0; fi
      echo "Error: still running after $limit s, so it was stopped. It hangs, or it ignored its options: $*"
      return 1
    fi
    sleep 1; left=$((left - 1))
  done
  wait "$program"
  local status=$?
  program=''
  return $status
}

run_app() { # seconds, app, options...: the app has to quit by itself
  local limit=$1 app=$2 name; shift 2
  name=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$app/Contents/Info.plist") || return 1
  run_for "$limit" false "$app/Contents/MacOS/$name" "$@"
}

package_app() { # engine, project file, configuration, new folder, log file: sets $app to the packaged app
  step "Package a $3 app" "$5" run_uat "$@"
  app=$(find_app "$4")
  [ -n "$app" ] || die "Packaging $3 reported success but left no .app in $4" "Full log: $5"
  codesign --verify --strict "$app" || die "The packaged app is incomplete." "Full log: $5"
}
run_uat() { # the same as package_app
  "$1/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun "-project=$2" -platform=Mac "-clientconfig=$3" \
    -build -cook -stage -pak -package -archive "-archivedirectory=$4" -nop4 -unattended -utf8output || return 1
  # Unreal also reports success if Xcode failed. Only a finished app gets this line.
  grep -q 'for running fully self-contained' "$5"
}
find_app() { find "$1" -name '*.app' -prune 2>/dev/null | head -1; }
