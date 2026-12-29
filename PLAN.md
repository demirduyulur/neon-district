# Neon district: plan and budgets

Unreal Engine 5 on a Mac mini M6 (12 CPU cores, 12 GPU cores, 16 GB). Written 29 December 2026.

**The game:** one dense, rainy-night district of about 1 km × 1 km, on foot and in three cars, with traffic, police chases and three short missions.

**The rule:** a packaged Shipping build under 8 GB of memory that holds these frame rates. If looks and frame rate conflict, frame rate wins.

| Mode in the settings menu | Rendered at | 1% lows | Average |
|---|---|---|---|
| **1080p** (default) | 1280×720, upscaled | 75 fps or better | 90 fps or better |
| **4K** | 1920×1080, upscaled | 40 fps or better | 50 fps or better, capped at 60 |

Native 4K isn't realistic on this GPU. By the budget below it would run at about 17 fps. The 4K mode starts from 1920×1080 because TAAU, the cheaper upscaler, can't start below half the width and height.

**How hard that is:** reviewers get about 55 fps from Cyberpunk 2077 at 1080p on this chip, with a low of 46.6 fps on Medium. We need lows 1.6 times higher in the 1080p mode. So we copy the mood of games like that, not how they render it: few real shadows, and glow, fog and wet reflections doing the work.

## Frame budget: 13.3 ms at 1080p, 25 ms at 4K

These are design targets, not measurements. The GPU and each CPU thread run side by side, so each has to fit by itself. Planning below the limit leaves room for spikes.

| GPU | 1080p, ms | 4K, ms | Game thread, both modes | ms |
|---|---|---|---|---|
| Buildings, cars, people | 2.6 | 4.0 | Traffic and pedestrians | 2.0 |
| Lighting | 1.6 | 3.0 | Vehicles and physics | 1.4 |
| Wet-road reflections, ambient occlusion | 1.4 | 2.0 | World streaming | 1.0 |
| Upscaling | 1.3 | 5.2 | Engine overhead | 1.0 |
| Shadows: the moon and 2 local lights | 1.2 | 1.2 | Animation | 0.8 |
| Fog, rain, glass | 1.2 | 1.8 | Player, camera, police, missions | 0.8 |
| Bloom, tonemapping, UI | 0.7 | 2.8 | UI and audio | 0.5 |
| **Planned** | **10.0** | **20.0** | **Planned** | **7.5** |
| Reserve for spikes | 3.3 | 5.0 | Reserve for spikes at 1080p | 5.8 |

The render thread gets 8 ms. In the 4K mode, upscaling costs more than anything else, so the upscaler test below matters most there. With the settings of the 1080p mode, a 4K frame would take about 23 ms. So the 4K mode renders reflections and fog at a lower resolution.

## Memory budget: 8 GB

| Textures | Engine, gameplay | Meshes | Render targets, shadows | Shaders, Metal | Physics, navigation | Audio, animation | **Planned** | Reserve |
|---|---|---|---|---|---|---|---|---|
| 1.8 | 1.4 | 0.9 | 0.7 | 0.6 | 0.4 | 0.4 | **6.2** | 1.8 |

The 4K mode needs about 0.5 GB more for render targets: 6.7 planned, 1.3 in reserve.

## Tests that decide the look (Stage 2)

Each option runs the same benchmark route three times, and the middle 1% low counts. I expect the cheap column to win. The numbers decide. The assets to download for this stage are in [CREDITS.md](CREDITS.md).

| | Cheap | Expensive | What we know so far |
|---|---|---|---|
| Geometry and shadows | Normal LODs, cascaded shadow maps | Nanite, Virtual Shadow Maps | Epic still marks both as beta on Mac |
| Indirect light | Reflection captures, SSR | Software Lumen | Supported on Mac |
| Upscaling: 60, 67, 70% at 1080p; 50% at 4K | TAAU | TSR, at 4K also from 40 and 44% | No published Mac timings found |
| MetalFX | Off | Community plugin | Its author calls it experimental |

## How we measure

- We measure **Shipping** builds, the same build you play. The launcher version of Unreal can't make Test builds.
- Shipping has no console, no setting overrides from the command line and no Unreal Insights. So the overlay, the logger and the benchmark's settings are our own C++, with Apple's Metal HUD as the cross-check. We hunt for bottlenecks in a Development build, then confirm every fix in Shipping.
- Both modes, same route, three runs each. Low Power Mode off, no frame cap, no generated frames.
- In the full screen of macOS, Unreal always waits for the screen, so the average can't rise above its refresh rate. Slower frames are measured truthfully: when a heavier picture kept the GPU busy for 14.5 ms, the benchmark showed 14.6 ms per frame.
- **1% low** means the average of the slowest 1% of frames, the stricter of the two common definitions.
- A flight doesn't count if the picture had the wrong resolution or the game changed the screen's refresh rate. The benchmark won't start with the editor open.
- Stages follow the brief. Each one ends with a packaged build, the benchmark log, screenshots and a commit. No stage starts while 1% lows are under 75 fps at 1080p or 40 fps at 4K.

## Risks, worst first

1. **The finished city may be too heavy.** The gray test street needs 3.16 ms of GPU time per frame. The budget above allows 10 ms for the real thing, and Stage 2 is the first test of that.
2. **16 GB is Epic's minimum for development.** They recommend 32. With 6 jobs at once, building this small project never swapped memory to the disk. The district will be much larger.
3. **A memory leak in packaged Mac builds.** Others report 1 to 2 MB per second on 5.8.4. In our 40-second flights memory grew by 4 to 5 MB, about a tenth of that rate. Only the 30-minute test can settle it, and it hasn't run yet. Repeat it at every stage. Fixing such a leak ourselves would need an engine compiled from source, which reportedly takes 200 to 330 GB.
4. **The 4K mode has never run.** This Mac's screen has 1920 × 1080 pixels.
5. **Updates can break packaging.** Unreal 5.8.4, Xcode 27.3 and macOS 27.0.1 work together. Unreal 5.8.3 and older reportedly fail with Xcode 27. After updating any of them, run `stage0/prove.sh` again.
6. **Shader stutter.** Precaching is on. Watch the worst frame when Stage 2 adds real materials.
7. **Other screens.** At 60 Hz the benchmark says UNCLEAR, because a game held at 60 can't show that it reaches 75. In the 4K mode, anything between 40 and 60 fps looks slightly uneven there. A screen with variable refresh rate avoids that.
8. **GitHub's free LFS space is 10 GB.** Only assets the game uses go into Git, not whole downloaded packs.

## Stage 0

Keep this repository out of folders that iCloud syncs, which can include Desktop and Documents. The sync adds file attributes that can break code signing.

Run both on the Mac, from the `stage0` folder:

- `bash check.sh` compares the Mac with Epic's requirements. It installs and changes nothing.
- `bash prove.sh` creates an empty C++ project and compiles it. Then it packages a Development and a Shipping app, launches each and checks that it renders 300 frames.

`NeonDistrict.uproject` names the Unreal version that passed, 5.8. The benchmark uses the newest 5.8 it finds.

The scripts find Xcode by themselves. The Unreal Editor only opens from Finder after Xcode has been selected once, which needs your password:

`sudo xcode-select -s /Applications/Xcode.app/Contents/Developer`

## Stage 1

The game takes over the screen while these run. Leave the Mac alone until they are done, because Esc ends the flight.

| Command | What it does | Time |
|---|---|---|
| `bash Tools/bench.sh` | Compiles the game, has the Unreal editor build a gray test street and packages a Shipping app. Then it flies the route three times in each mode that fits the screen and prints PASS, FAIL or UNCLEAR. | 5 min |
| `bash Tools/bench.sh --soak` | The leak test: builds the same way, then flies for 30 minutes. It fails if the last lap needs over 0.3 GB more memory than the first. | 33 min |
| `bash Tools/shots.sh` | Takes 8 pictures of the packaged game, always at the same spots. | 1 min |
| `bash Tests/keys.sh` | Presses every key in the running game and checks what it does. | 1 min |

Results go into `Benchmarks`, pictures into `Screenshots`. The top of each file lists its options.

To play, open the app in `Packaged/Shipping/Mac`. Fly with WASD and the mouse.

| Key | What it does |
|---|---|
| O | Shows or hides the overlay: fps, frame times, GPU time, 1% low, worst frame, memory. Red means a limit or target is missed. |
| B | Starts the benchmark flight |
| M | Switches between 1080p and 4K, if the screen has at least 3840 × 2160 pixels |
| Esc | Quits |

To compare the overlay with Apple's own counter, start the app like this:

`MTL_HUD_ENABLED=1 Packaged/Shipping/Mac/*.app/Contents/MacOS/*`

The route, the modes and every limit are in `Config/DefaultGame.ini`. The street comes from `Tools/make_test_street.py`.

## Status

**Stage 0 is done. Stage 1 is built, passed its benchmark and is ready to play.** Only its 30-minute leak test is still open. Everything was measured on this Mac on 29 December 2026 with Unreal 5.8.4, Xcode 27.3 and macOS 27.0.1.

| 1080p mode, gray test street, Shipping | Measured | Limit or target |
|---|---|---|
| 1% low | 175.0 fps | 75 |
| Average | 180.0 fps, the most this 180 Hz screen can show | 90 |
| Worst frame | 5.8 ms in two flights, 67.2 ms in one | |
| GPU time per frame | 3.16 ms | |
| Memory | 2.05 GB | 8 |
| 1% low over 30 minutes | not tested yet | 75 |
| Memory growth over 30 minutes | not tested yet | 0.3 GB |

The street is only 518 plain boxes with 17 lamps, without textures, rain, cars or people. So these numbers show that the base is fast, not that the finished game will be.

Apple's own counter agrees: 179.7 fps and 2.05 GB there, 179.9 fps and 2.05 GB in our log of the same flight. macOS hides Apple's GPU times from the log, so those aren't compared.

**Open question:** one flight had a single frame of 67 ms, and I haven't found the cause. The GPU wasn't busy at that moment, Metal stored no new shaders, and the macOS log shows nothing unusual in that second. During all flights a stuck iPhone simulator was using about two of the twelve CPU cores. The leak test should run without it, and will show whether such frames come back.

What the first real runs changed:

- **Full screen.** Unreal's own full screen switched this 180 Hz monitor to 50 Hz, and macOS then left its Game Mode. The game now uses the full screen of macOS. The 1% low rose from 112 to about 175 fps. Apart from the 67 ms frame above, the worst frame fell from 24 to 6 ms.
- **Neon.** Unreal's automatic exposure burned every sign out to white. The street now has a fixed exposure.

Not tested yet: 30 minutes without a break, the 4K mode, and every key by hand. The key test gives key presses to Unreal the way macOS does, but no finger was involved.

## Sources

Read through web search on 29 December 2026.

- Epic: [macOS requirements](https://dev.epicgames.com/documentation/unreal-engine/macos-development-requirements-for-unreal-engine?lang=en-US), [5.9 release notes](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-5-9-release-notes?lang=en-US), [5.8.4 hotfix](https://forums.unrealengine.com/t/5-8-4-hotfix-released/2842775), [build configurations](https://dev.epicgames.com/documentation/unreal-engine/build-configurations-reference-for-unreal-engine), [Test builds on launcher engines](https://issues.unrealengine.com/issue/UE-145482), [Insights in Shipping](https://dev.epicgames.com/community/learning/knowledge-base/WjEy/unreal-engine-profiling-on-device-with-unreal-insights), [PSO precaching](https://dev.epicgames.com/documentation/en-us/unreal-engine/pso-precaching-for-unreal-engine), [TAAU's lower limit](https://docs.unrealengine.com/4.27/en-US/API/Runtime/Engine/FSceneViewScreenPercentageConfig/kMinTAAUpsampleR-/index.html) (4.27 docs, the newest that show the value)
- Apple: [Mac mini M6 specs](https://support.apple.com/en-us/128108), [Metal HUD](https://developer.apple.com/documentation/xcode/monitoring-your-metal-apps-graphics-performance), [memory footprint](https://developer.apple.com/videos/play/wwdc2022/10106/)
- GitHub: [LFS limits](https://docs.github.com/billing/managing-billing-for-git-large-file-storage/about-billing-for-git-large-file-storage)
- Reports from users and press: [setting overrides in Shipping](https://forums.unrealengine.com/t/configuration-flags-ue-5-5-4/2587610), [Xcode 27 packaging bug](https://forums.unrealengine.com/t/ue5-8-unable-to-build-game-on-macos-27/2746676), [macOS 27 on new Macs](https://macrumors.com/2026/08/27/new-macs-to-ship-with-macos-golden-gate/), [Xcode 26 on macOS 27](https://github.com/Maipac/Mac-native-shooter/pull/3), [5.8.4 signature check](https://forums.unrealengine.com/t/ue-5-8-4-mac-build-58902052-fails-code-signature-verification-after-launcher-verify/2877184), [iCloud and code signing](https://github.com/ChordanDev/proyectoMed/pull/374), [leak on 5.8.4](https://kynris.com/news/mac-unreal-metal-memory-leak-report-gains-another-independent-reproduction), [leak rate](https://developer.apple.com/forums/thread/812368), [locked at 60 fps](https://forums.unrealengine.com/t/mac-fps-locked-at-60/2026573), [MetalFX plugin](https://github.com/LocketGoma/MetalFX), source build size ([guide](https://medium.com/engineworks/building-unreal-engine-5-from-source-on-macos-with-cursor-and-ushell-82c00ef80bcf), [user reports](https://forums.unrealengine.com/t/ue5-for-m1-apple-silicon/259580))
- Cyberpunk 2077 on the M6: [Engadget](https://www.engadget.com/2263471/apple-mac-mini-m6-review/), [Tom's Guide](https://www.tomsguide.com/computing/apple-desktops/mac-mini-m6-review), [nyaa.sh](https://nyaa.sh/reviews/mac-mini-m6-gaming)
