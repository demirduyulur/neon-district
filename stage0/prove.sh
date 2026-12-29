#!/bin/bash
# Stage 0, part 2: prove the toolchain. Creates an empty C++ project, compiles it, packages it as a
# Mac app, launches the app and waits for it to render 300 frames.
# Installs nothing. Everything goes into one new folder that you can delete afterwards.
#
# Usage: bash prove.sh [--engine DIR] [--out DIR] [--jobs N] [--configs "Development Shipping"]
#   --engine   Unreal Engine folder (default: the newest one found)
#   --out      where to create the new folder (default: ~/UnrealProjects)
#   --jobs     parallel compile and shader jobs (default: 1.5 GB each, 6 GB left for macOS)
#   --configs  what to package (default: both. Shipping is what we measure, Development is for Unreal Insights)
set -u
if [ "$(uname -s)" != Darwin ]; then echo "Run this on the Mac you build and play on."; exit 2; fi
here=$(cd "$(dirname "$0")" && pwd)
. "$here/common.sh"

engine='' out="$HOME/UnrealProjects" jobs='' configs='Development Shipping'
while [ $# -gt 0 ]; do
  [ $# -ge 2 ] || die "$1 needs a value."
  case $1 in
    --engine) engine=${2%/} ;; --out) out=${2%/} ;; --jobs) jobs=$2 ;; --configs) configs=$2 ;;
    *) die "Unknown option $1. See the top of this file." ;;
  esac
  shift 2
done
case $out in /*) ;; *) out="$PWD/$out" ;; esac
case $engine in '' | /*) ;; *) engine="$PWD/$engine" ;; esac

# --- Can this work at all?
if [ -z "$engine" ]; then engine=$(newest_engine ''); fi
require_tools "$engine" "$configs"
require_unsynced "$out" "Pick another folder with --out."
if [ -z "$jobs" ]; then jobs=$(job_limit); fi

# --- Create the project
run="$out/ToolchainProof-$(date +%Y%m%d-%H%M%S)"
project="$run/ToolchainProof/ToolchainProof.uproject"
logs="$run/logs"
result="$run/result.txt"
mkdir -p "$out"
mkdir "$run" || die "Can't create a new folder $run"
mkdir -p "$logs" "$run/ToolchainProof"
cp -R "$here/ToolchainProof/Source" "$here/ToolchainProof/Config" "$run/ToolchainProof/" || die "Can't copy the project"

association=''
if [ "$(engine_kind "$engine")" = launcher ]; then association=$(engine_version "$engine" | cut -d. -f1,2); fi
map=/Engine/Maps/Entry
if [ -f "$engine/Engine/Content/Maps/Templates/Template_Default.umap" ]; then map=/Engine/Maps/Templates/Template_Default; fi
sed "s|@ENGINE_ASSOCIATION@|$association|" "$here/ToolchainProof/ToolchainProof.uproject.in" >"$project"
ini="$run/ToolchainProof/Config/DefaultEngine.ini"
sed -e "s|@DEFAULT_MAP@|$map|" -e "s|@UNUSED_SHADER_THREADS@|$(($(sysctl -n hw.physicalcpu) - jobs))|" "$ini.in" >"$ini" && rm "$ini.in"
limit_compile_jobs "$run/ToolchainProof" "$jobs"

# --- Record the peaks, to see whether the job limit suits this Mac's memory
swap_mb() { sysctl -n vm.swapusage | sed -n 's/.*used = \([0-9]*\).*/\1/p'; }
swap_before=$(swap_mb)
(
  compilers=0 shaders=0 swap=$swap_before
  while :; do
    n=$(pgrep -x 'clang(\+\+)?' | wc -l); if [ "$n" -gt "$compilers" ]; then compilers=$((n)); fi
    n=$(pgrep ShaderCompile | wc -l); if [ "$n" -gt "$shaders" ]; then shaders=$((n)); fi
    n=$(swap_mb); if [ "${n:-0}" -gt "$swap" ]; then swap=$n; fi
    echo "$compilers $shaders $swap" >"$logs/peaks"
    sleep 2
  done
) &
helper=$!

# --- Compile, package, launch
say "Toolchain proof: Unreal $(engine_version "$engine") ($(engine_kind "$engine")), Xcode $(xcode_version), macOS $(sw_vers -productVersion), $jobs parallel jobs"
echo "Working in $run"
echo
step "Compile the C++ project" "$logs/compile.log" \
  "$engine/Engine/Build/BatchFiles/Mac/Build.sh" ToolchainProofEditor Mac Development "-project=$project" -waitmutex

for c in $configs; do
  package_app "$engine" "$project" "$c" "$run/Packaged/$c" "$logs/package-$c.log"
  step "Launch the $c app" "$logs/launch-$c.log" run_app "${LAUNCH_LIMIT:-300}" "$app" -ProveToolchain -windowed -ResX=1280 -ResY=720
  proof=$(grep -a '^TOOLCHAIN_PROOF ' "$logs/launch-$c.log")
  [ -n "$proof" ] || die "The $c app started and quit without rendering 300 frames." "Full log: $logs/launch-$c.log"
  say "        ${proof#TOOLCHAIN_PROOF }"
  say "        $(du -sm "$app" | cut -f1) MB: $app"
done

read -r compilers shaders swap <"$logs/peaks"
say "  Peaks: $compilers compilers and $shaders shader workers at once, swap $swap_before MB before and $swap MB at most"
echo
say "PASS: compiled, packaged and launched. This is an empty scene, so its frame rate says nothing about the game."
echo "Saved to $result"
