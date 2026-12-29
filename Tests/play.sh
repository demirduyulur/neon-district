#!/bin/bash
# Lets a robot play the game and prints how it went. It presses the same keys as a person, needs no window and no packaged game.
#
# Usage: bash Tests/play.sh [--fps N] [--minutes N] [--seed N] [--pictures] [--real-time] [tour ...]
#   tours         walk drive cars chaos menus Umbrella Blackout TailLights (default: all of them, the missions in one go)
#                 Tours joined with commas play in the same game: Umbrella,Blackout
#                 A mission can start at a checkpoint: Blackout@3
#   --fps         frames per second of the game (default: 60). The game runs as fast as it can, so 5 minutes take less than one.
#   --minutes     length of walk and chaos (default: 5)
#   --seed        other places, cars and keys (default: 7)
#   --pictures    renders without a window and saves a picture of every stage. Slower.
#   --real-time   normal speed instead of as fast as possible
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
engine="${UNREAL:-/Users/Shared/Epic Games/UE_5.8}"
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"

fps=60 minutes=5 seed=7 render=-nullrhi pace=-benchmark tours=''
while [ $# -gt 0 ]; do
  case $1 in
    --fps | --minutes | --seed)
      [ $# -ge 2 ] || { echo "$1 needs a number."; exit 2; }
      case $1 in --fps) fps=$2 ;; --minutes) minutes=$2 ;; --seed) seed=$2 ;; esac
      shift ;;
    --pictures) render=-RenderOffscreen ;;
    --real-time) pace='' ;;
    -*) echo "Unknown option $1. See the top of this file."; exit 2 ;;
    *) tours="$tours $1" ;;
  esac
  shift
done
if [ "$render" = -RenderOffscreen ]; then pace=''; fi # Pictures need the streaming of real time.
[ -n "$tours" ] || tours='walk drive cars chaos menus Umbrella,Blackout,TailLights'

out="$here/Saved/Bot/$(date +%Y%m%d-%H%M%S)"
mkdir -p "$out" || exit 2
line='%-12s %-7s %8s %9s %9s %6s %4s  %s\n'
# shellcheck disable=SC2059
printf "$line" Tour Result Seconds 'Frame ms' 'Worst ms' 'GB' Odd Reasons
status=0
for tour in $tours; do
  log="$out/${tour//[^A-Za-z0-9]/-}.log"
  start=-NeonStart
  case ,$tour, in *,menus,*) start='' ;; esac # Only this tour looks at the start screen.
  # The game writes a line at least every five seconds. Without one for two minutes it hangs, and "sample" shows where.
  # shellcheck disable=SC2086
  ${PLAY_WRAPPER:-} /usr/bin/perl -e '
    use POSIX ":sys_wait_h";
    my ($log, $limit, @game) = @ARGV;
    my $pid = fork;
    if (!$pid) { open STDOUT, ">", "$log.out"; open STDERR, ">&STDOUT"; exec @game; exit 127 }
    my ($size, $quiet, $begin) = (0, time, time);
    while (waitpid($pid, WNOHANG) == 0) {
      sleep 1;
      my $now = -s $log || 0;
      ($size, $quiet) = ($now, time) if $now != $size;
      if (time - $quiet > 120 || time - $begin > $limit) {
        system("/usr/bin/sample", $pid, "3", "-file", "$log.sample.txt") if time - $quiet > 120;
        open my $f, ">>", "$log.out"; print $f "PLAY_STOPPED " . (time - $quiet > 120 ? "hangs" : "takes longer than $limit seconds") . "\n"; close $f;
        kill "TERM", $pid; sleep 5; kill "KILL", $pid;
      }
    }
    exit($? >> 8 || ($? & 127 ? 1 : 0))' "$log" "${PLAY_LIMIT:-1800}" \
    "$engine/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor" "$here/NeonDistrict.uproject" "${PLAY_MAP:-/Game/Maps/District}" -game "$render" \
    -windowed -ResX=1280 -ResY=720 "-NeonBot=$tour" "-NeonBotOut=$out" "-NeonBotMinutes=$minutes" "-NeonBotSeed=$seed" $start $pace "-fps=$fps" ${PLAY_OPTIONS:-} \
    -unattended -nocrashreports -ddc=InstalledNoZenLocalFallback -nosplash -nosound -stdout -FullStdOutLogOutput "-abslog=$log"
  ended=$?
  [ -f "$log.out" ] || log="$log" # nothing to read
  while IFS= read -r result; do
    field() { printf '%s\n' "$result" | sed -n "s/.* $1=\([^ ]*\).*/\1/p"; }
    passed=ok
    [ "$(field passed)" = yes ] || passed=FAILED status=1
    # shellcheck disable=SC2059
    printf "$line" "$(field tour)" "$passed" "$(field seconds)" "$(field frame_ms)" "$(field worst_ms)" "$(field memory_gb)" "$(field odd)" "${result##* reasons=}"
  done < <(grep -a 'NEON_BOT .* RESULT ' "$log.out" 2>/dev/null)
  if ! grep -qa 'NEON_BOT_DONE' "$log.out" 2>/dev/null; then
    status=1
    why=$(grep -aE 'PLAY_STOPPED|Fatal error|Assertion failed|Unhandled Exception|=== Critical|could not be' "$log.out" 2>/dev/null | head -1 | sed -E 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-200)
    # shellcheck disable=SC2059
    printf "$line" "$tour" CRASHED '' '' '' '' '' "${why:-the game ended with code $ended}. Last: $(grep -a 'NEON_BOT t=' "$log.out" 2>/dev/null | tail -1 | sed 's/.*NEON_BOT //' | cut -c1-160)"
  fi
  # Things that Unreal complains about: they don't stop the game here, but they are mistakes.
  grep -aE 'Ensure condition failed|Script Msg|Accessed None' "$log.out" 2>/dev/null | sed -E 's/^\[[^]]*\]\[[^]]*\]//' | sort | uniq -c | sort -rn | head -3 | cut -c1-200
done
echo "Logs${render:+ and pictures}: $out"
exit $status
