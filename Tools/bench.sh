#!/bin/bash
# Builds and packages the game, then benchmarks it: the camera travels through the city three times and
# the flight with the middle 1% low counts. Installs nothing and leaves the files in Git alone.
#
# Usage: bash Tools/bench.sh [--modes 1080p] [--runs N] [--set "r.A=1;r.B=2"] [--soak] [--no-build | --build-only] [--engine DIR]
#   --modes       screen modes to measure, from Config/DefaultGame.ini (default: 1080p)
#   --runs        flights per mode (default: 3)
#   --set         graphics settings to try out in this benchmark only
#   --soak        leak test instead: one flight of 30 minutes in the 1080p mode
#   --no-build    measure the app from last time again
#   --build-only  build and package, but measure nothing
#   --engine      Unreal Engine folder (default: the newest one of the version named in the .uproject file)
set -u
if [ "$(uname -s)" != Darwin ]; then echo "Run this on the Mac you build and play on."; exit 2; fi
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/stage0/common.sh"

modes=1080p flights=3 minutes='' settings='' build=yes measure=yes engine=''
while [ $# -gt 0 ]; do
  case $1 in
    --soak) modes=1080p flights=1 minutes=30 ;;
    --no-build) build=no ;;
    --build-only) measure=no ;;
    --modes | --runs | --set | --engine)
      [ $# -ge 2 ] || die "$1 needs a value."
      case $1 in --modes) modes=$2 ;; --runs) flights=$2 ;; --set) settings=$2 ;; --engine) engine=${2%/} ;; esac
      shift ;;
    *) die "Unknown option $1. See the top of this file." ;;
  esac
  shift
done
case $flights in '' | 0* | *[!0-9]*) die "--runs needs a number, such as 3." ;; esac
case $engine in '' | /*) ;; *) engine="$PWD/$engine" ;; esac
if [ $build$measure = nono ]; then die "--no-build and --build-only together leave nothing to do."; fi

project="$root/NeonDistrict.uproject"
config="$root/Config/DefaultGame.ini"
packaged="$root/Packaged/Shipping"

# --- Anything that would spoil the numbers or the build?
require_unsynced "$root" "Move the project to another folder, such as ~/UnrealProjects."
if [ "$(pmset -g 2>/dev/null | awk '/lowpowermode/ { print $2; exit }')" = 1 ]; then
  die "Low Power Mode is on, which slows the game down." "Turn it off in System Settings > Energy."
fi
if pgrep 'UnrealEditor($|-)' >/dev/null; then # not UnrealEditorServices, a small helper of the Epic launcher
  die "The Unreal Editor is open. It takes memory and GPU time away from the game." "Close it, then start this again."
fi

displays=$(system_profiler SPDisplaysDataType 2>/dev/null)
width=$(printf '%s\n' "$displays" | screen_width)
rates=$(printf '%s\n' "$displays" | screen_rates)
whole_rates=" $(printf '%s\n' "$rates" | awk '{ printf "%.0f ", $1 }')"
fitting='' skipped='' planned=0
for mode in $modes; do
  pixels=$(sed -n "s/^+Modes=(Name=\"$mode\",Width=\([0-9]*\),.*/\1/p" "$config")
  [ -n "$pixels" ] || die "The game has no $mode mode. Its modes are in Config/DefaultGame.ini."
  if [ "${width:-$pixels}" -ge "$pixels" ]; then fitting="$fitting $mode" planned=$((planned + flights))
  else skipped="$skipped$mode: not measured. This screen is only $width pixels wide, and the mode needs $pixels."$'\n'; fi
done
skipped=${skipped%$'\n'}
if [ "$build" = yes ] && [ "$(wc -c <"$root/Content/Maps/District.umap" 2>/dev/null || echo 0)" -lt 1000 ]; then
  die "The city isn't in Content/Maps." "Git LFS stores it. Get it with: git lfs pull"
fi
if [ -z "$fitting" ] && [ $measure = yes ]; then
  die "$skipped" "If the screen stands upright, turn it: System Settings > Displays > Rotation. To only build: --build-only"
fi

if [ "$build" = yes ]; then
  version=$(json_value "$project" EngineAssociation)
  if [ -z "$engine" ]; then engine=$(newest_engine "$version"); fi
  if [ -z "$engine" ] && [ -n "$version" ]; then die "NeonDistrict.uproject asks for Unreal $version, and this Mac doesn't have it."; fi
  require_tools "$engine" Shipping
  code=$(git -C "$root" rev-parse --short HEAD 2>/dev/null)
  if [ -n "$(git -C "$root" status --porcelain -- . ':!Benchmarks' 2>/dev/null)" ]; then code="$code with uncommitted changes"; fi
  built="Code ${code:-of unknown version}, Unreal $(engine_version "$engine") ($(engine_kind "$engine")), Xcode $(xcode_version)"
else
  app=$(find_app "$packaged")
  [ -n "$app" ] || die "There is no packaged app yet. Start this once without --no-build."
  built=$(cat "$packaged/built.txt")
fi

# --- Build
results="$root/Benchmarks/$(date +%Y%m%d-%H%M%S)"
logs="$results/logs"
result="$logs/result.txt"
mkdir -p "$logs" || die "Can't create $logs"
say "$(sysctl -n machdep.cpu.brand_string) with $(mem_gb) GB, macOS $(sw_vers -productVersion), $(date '+%Y-%m-%d %H:%M')"
say "$built"
if [ -n "$settings" ]; then say "Trying out: $settings"; fi
echo

caffeinate -di -t 10800 & # keeps the Mac awake and the screen on, for three hours at most
helper=$!

if [ "$build" = yes ]; then
  limit_compile_jobs "$root" "$(job_limit)"
  step "Check the frame statistics" "$logs/tests.log" bash "$root/Tests/run.sh"
  step "Compile the game" "$logs/compile.log" \
    "$engine/Engine/Build/BatchFiles/Mac/Build.sh" NeonDistrictEditor Mac Development "-project=$project" -waitmutex
  # The app from last time stays until the new one is finished.
  rm -rf "$packaged.new"
  package_app "$engine" "$project" Shipping "$packaged.new" "$logs/package.log"
  # Unreal only warns about a broken material and shows grey squares instead.
  broken=$(grep -aho 'Failed to compile Material [^ ]*' "$logs/package.log" | sort -u)
  [ -z "$broken" ] || die "Some materials don't work, so they would be grey in the game:" "$broken"
  rm -rf "$packaged"
  mv "$packaged.new" "$packaged"
  app=$(find_app "$packaged")
  echo "$built" >"$packaged/built.txt"
  # Two more copies of the same app that Unreal leaves behind
  rm -rf "$root/Saved/StagedBuilds" "$root/Binaries/Mac/NeonDistrict-Mac-Shipping.app"
fi
if [ $measure = no ]; then
  echo
  echo "Built, not measured: $app"
  echo "To measure it: bash Tools/bench.sh --no-build"
  exit 0
fi

# --- Fly
field() { printf '%s\n' "$1" | sed -n "s/.* $2=\([^ ]*\).*/\1/p"; } # result line, name -> value

fly() { # mode, number of the flight
  local log="$logs/$1-$2.log" line hz
  run_app $((${LAUNCH_LIMIT:-300} + ${minutes:-0} * 60)) "$app" -NeonBenchmark "-NeonMode=$1" ${minutes:+"-NeonMinutes=$minutes"} ${settings:+"-NeonSet=$settings"} >"$log" 2>&1 ||
    die "Flight $2 in the $1 mode failed." "$(explain "$log")"
  line=$(grep -a '^NEON_BENCHMARK ' "$log" | tail -1)
  if grep -qa '^NEON_STOPPED' "$log"; then
    die "Somebody closed the game during flight $2, for example with Esc." "Start this again with --no-build, and leave the Mac alone until it's done."
  fi
  [ -n "$line" ] || die "The game quit without a result." "Full log: $log"
  if [ "$(field "$line" config)" != Shipping ]; then die "This is a $(field "$line" config) app. Only Shipping counts."; fi
  if [ "$(field "$line" mode)" != "$1" ] || [ -z "$(field "$line" leak_test)" ]; then
    die "The packaged app is older than this script or the $1 mode." "Start this again without --no-build."
  fi
  if [ "$(field "$line" picture_test)" != pass ]; then
    echo; echo "Asked for: $(sed -n "s/^+Modes=(Name=\"$1\",\(.*\),FrameCap.*/\1/p" "$config")"
    if [ "$(/usr/libexec/PlistBuddy -c 'Print :NSHighResolutionCapable' "$app/Contents/Info.plist" 2>/dev/null)" != true ]; then
      echo "The app's Info.plist doesn't set NSHighResolutionCapable to true. Without it, macOS can halve the resolution."
    fi
    die "The picture was $(field "$line" width) x $(field "$line" height), rendered at $(field "$line" percent)%, or the camera left the route. The numbers don't count." "Full log: $log"
  fi
  hz=$(field "$line" screen_hz)
  if [ -n "$rates" ] && [ "${whole_rates#* "$hz" }" = "$whole_rates" ]; then
    die "The game switched the screen to $hz Hz, so most of its frames never showed. The desktop runs at:$whole_rates" "Full log: $log"
  fi
  printf '%s\n' "$line" >>"$logs/flights.txt"
  say "$(printf '%-7s %-6s %8s %8s %8s ms %6s ms %6s GB' "$1" "$2" "$(field "$line" average)" "$(field "$line" low)" "$(field "$line" worst_ms)" "$(field "$line" gpu_ms)" "$(field "$line" memory_gb)")"
}

export LC_ALL=C # so everything writes 3.5, also on a Mac that would write 3,5
echo
echo "Flying. Leave the Mac alone for about $((planned * (1 + ${minutes:-0}))) minutes."
echo
say "$(printf '%-7s %-6s %8s %8s %11s %9s %9s' Mode Flight Average '1% low' Worst GPU Memory)"
for ((flight = 1; flight <= flights; flight++)); do
  for mode in $fitting; do fly "$mode" "$flight"; done
done

# --- Judge
status=0 notes=''
note() { notes="$notes$1"$'\n'; }

judge() { # mode
  local all middle memory verdict held hz
  all=$(grep -F " mode=$1 " "$logs/flights.txt")
  middle=$(printf '%s\n' "$all" | while IFS= read -r line; do printf '%s\t%s\n' "$(field "$line" low)" "$line"; done |
    sort -n | sed -n "$(((flights + 1) / 2))p" | cut -f2-)
  memory=$(printf '%s\n' "$all" | while IFS= read -r line; do field "$line" memory_gb; done | sort -n | tail -1)
  # Unreal can't go faster than the screen, and some Macs reportedly lock games at 60 fps. The GPU then idles in every frame.
  hz=$(field "$middle" screen_hz)
  held=$(awk -v ms="$(field "$middle" median_ms)" -v gpu="$(field "$middle" gpu_ms)" -v hz="$hz" 'BEGIN {
    if (gpu < 0.8 * ms) for (n = 1; hz / n >= 20; n++) if (ms * hz / n > 980 && ms * hz / n < 1020) { printf "%.0f", hz / n; exit }
  }')

  if [ "${all#*memory_test=fail}" != "$all" ] || [ "${all#*leak_test=fail}" != "$all" ]; then verdict=FAIL
  elif [ "$(field "$middle" fps_test)" = pass ]; then verdict=PASS
  elif [ -n "$held" ] && [ "$held" -lt "$(field "$middle" low_limit)" ]; then
    verdict=UNCLEAR
    note "$1: the screen seems to hold the game at $held fps, so this can't show how fast it really is. The GPU needed $(field "$middle" gpu_ms) ms per frame."
  else verdict=FAIL; fi
  if [ "$held" = "$hz" ] && [ $verdict != UNCLEAR ]; then
    note "$1: the screen shows $hz frames per second, so the average can't go higher. The GPU was busy for $(field "$middle" gpu_ms) of the $(field "$middle" median_ms) ms per frame."
  fi
  if [ $verdict != PASS ]; then status=1; fi
  say "$(printf '%-7s %-8s %13s %13s %8s ms %6s GB (%s)' "$1" $verdict "$(field "$middle" low) ($(field "$middle" low_limit))" \
    "$(field "$middle" average) ($(field "$middle" average_target))" "$(field "$middle" worst_ms)" "$memory" "$(field "$middle" memory_limit_gb)")"

  if [ $verdict = PASS ] && awk -v a="$(field "$middle" average)" -v b="$(field "$middle" average_target)" 'BEGIN { exit !(a < b) }'; then
    note "$1: passed, but the average is below the target of $(field "$middle" average_target) fps."
  fi
  if [ -n "$minutes" ]; then
    note "$(awk -v from="$(field "$middle" memory_first_lap_gb)" -v to="$(field "$middle" memory_last_lap_gb)" -v minutes="$minutes" -v limit="$(field "$middle" memory_limit_gb)" 'BEGIN {
      if (to - from < 0.05) { printf "Memory stayed level: at most %.2f GB in the first lap and %.2f GB in the last one, %d minutes later.", from, to, minutes; exit }
      printf "Memory grew from %.2f GB in the first lap to %.2f GB in the last one, %d minutes later. That is %.1f MB per minute.", from, to, minutes, (to - from) * 1024 / minutes
      if (to < limit) printf " At this rate it reaches %d GB in another %.1f hours.", limit, (limit - to) / (to - from) * minutes / 60
    }')"
  fi
}

say ""
say "$(printf '%-7s %-8s %13s %13s %11s %13s' Mode Result '1% low' Average Worst Memory)"
for mode in $fitting; do judge "$mode"; done
say "In brackets: the limit, or for the average the target. The flight with the middle 1% low counts, and the highest memory of all."
first=$(head -1 "$logs/flights.txt")
say "Screen: $(field "$first" screen_hz) Hz during the flights. Shader precaching: $(field "$first" shader_precaching)."
if [ -n "$skipped" ]; then say "$skipped"; fi
if [ -n "$notes" ]; then say "${notes%$'\n'}"; fi

# macOS can hide a sandboxed app's files from other programs, so this comes last and may fail.
while IFS= read -r line; do
  log=${line##* csv=}
  cp "$log" "$results/" 2>/dev/null || hidden=$log
done <"$logs/flights.txt"
echo
if [ -n "${hidden:-}" ]; then echo "This script can't read the frame-by-frame logs. The game reported this place: $hidden"; fi
cp "$result" "$results/result.txt"
echo "Saved to $results/result.txt"
echo "To play: open \"$app\""
exit $status
