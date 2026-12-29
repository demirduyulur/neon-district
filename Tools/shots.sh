#!/bin/bash
# Takes pictures of the packaged game, always at the same spots of the benchmark route, so that two
# versions can be compared side by side. Installs nothing.
#
# Usage: bash Tools/shots.sh [--mode 1080p] [--count N]
#   --mode   screen mode (default: 1080p)
#   --count  pictures per lap (default: 8)
set -u
if [ "$(uname -s)" != Darwin ]; then echo "Run this on the Mac you build and play on."; exit 2; fi
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/stage0/common.sh"

mode=1080p count=8
while [ $# -gt 0 ]; do
  [ $# -ge 2 ] || die "$1 needs a value."
  case $1 in --mode) mode=$2 ;; --count) count=$2 ;; *) die "Unknown option $1. See the top of this file." ;; esac
  shift 2
done
case $count in '' | 0* | *[!0-9]*) die "--count needs a number, such as 8." ;; esac

app=$(find_app "$root/Packaged/Shipping")
[ -n "$app" ] || die "There is no packaged app yet. Start this first: bash Tools/bench.sh --build-only"

shots="$root/Screenshots/$(date +%Y%m%d-%H%M%S)-$mode"
mkdir -p "$shots" || die "Can't create $shots"
caffeinate -di -t 600 & # keeps the screen on
helper=$!
echo "Taking $count pictures. Leave the Mac alone for about a minute."
run_app "${LAUNCH_LIMIT:-300}" "$app" -NeonBenchmark "-NeonMode=$mode" "-NeonShots=$count" >"$shots/game.log" 2>&1 ||
  die "The game failed." "$(explain "$shots/game.log")"
line=$(grep -a '^NEON_SHOTS ' "$shots/game.log" | tail -1)
if grep -qa '^NEON_STOPPED' "$shots/game.log"; then die "Somebody closed the game, for example with Esc."; fi
[ -n "$line" ] || die "The game quit without a result." "Full log: $shots/game.log"
folder=${line##* folder=}
mv "$folder/$mode"-*.png "$shots/" || die "Can't move the pictures. The game reported this place: $folder"
found=$(find "$shots" -name '*.png' | wc -l)
[ $((found)) -eq "$count" ] || die "Only $((found)) of $count pictures arrived." "Full log: $shots/game.log"
echo "Saved to $shots"
