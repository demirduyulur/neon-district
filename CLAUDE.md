# Neon district

This is the brief of 29 December 2026. Later decisions are worked in and marked **(changed)** or **(added)**.
`PLAN.md` has the budgets, tests, risks and current status. Read it before starting work.

Build me an original open-world action/driving game for macOS in Unreal Engine 5. Work as lead engine programmer, technical artist and game designer.

## Target machine

Mac mini M6: 12-core CPU, 12-core GPU, 16GB unified memory, 153GB/s. I build and play on this same machine.

## Hard rule: performance

- 1% lows of 75 fps or higher (13.3 ms per frame) at 1080p output. Aim for a 90+ fps average.
- A selectable 4K mode with 40-60 fps. **(added)**
- Measure in a packaged Shipping build, never in the editor. **(changed: was Test, which the launcher version of Unreal can't make)**
- Generated/interpolated frames do NOT count.
- Packaged game uses under 8GB of memory in total.
- If visuals and frame rate conflict, frame rate wins.

## Stage 0: check before building

- Check my macOS, Xcode, free disk space and Unreal version against Epic's current macOS requirements page. Tell me about any mismatch.
- Install nothing without asking me.
- Prove the toolchain works: compile, package and launch an empty C++ project.

## How to work in Unreal

- Gameplay in C++. Tunable values in config files or data assets.
- Create levels, materials and assets with Unreal Python editor scripts, run from the command line where possible.
- Keep Blueprints minimal. If a step needs the editor UI, give me exact clicks.
- Limit parallel compile and shader jobs to suit 16GB of memory.
- Use Git with LFS. Check docs for my exact version; never guess APIs.

## Visual target

The mood of a modern AAA neon city, with original names, characters, vehicles, logos and map. Copy nothing from existing games.

- Rainy night first: wet reflective roads, neon signs, fog, lit windows, bloom, filmic tonemapping
- Few shadow-casting lights; fake the rest with emissives and decals
- Hardware ray tracing, MegaLights and path tracing off

## Test these, then choose by measured frame time

- Nanite + Virtual Shadow Maps vs. normal LODs + cascaded shadow maps
- Software Lumen vs. no Lumen with reflection captures and SSR
- TSR vs. TAAU upscaling, from about 60-70% screen percentage
- MetalFX only if a plugin proves stable on my exact engine version

## World

One dense district of about 1 km x 1 km. Quality over size.

- World Partition streaming, HLOD, instanced modular buildings, PCG
- Strict texture streaming pool; precache PSOs to avoid shader stutter
- Pooled traffic and pedestrians, simplified AI at distance
- Day/night cycle and weather only after rainy night hits 75 fps

## Gameplay

- Third-person on-foot movement with a smooth camera
- Enter/exit cars, Chaos Vehicles, arcade-realistic handling, 3 distinct vehicles
- Traffic, pedestrians, a wanted/chase system
- 3 short missions, minimap, save/load, pause and settings menus
- Keyboard/mouse and controller support via Enhanced Input

## Assets

Procedural, CC0, or free Fab/Epic assets whose license allows this use. Give me a shopping list with sizes and I will download them. Record sources and licenses in CREDITS.md. Keep textures at 2K or below unless you can justify more.

## Build order (stop after each stage so I can play it)

1. Fps/frame-time/memory overlay and an automated benchmark route that logs average fps, 1% lows and worst frame
2. One finished street block at final quality, with the tests above
3. Walking, camera, driving
4. World streaming and the full district
5. Traffic, pedestrians, chases
6. Missions, UI, audio, saving
7. Optimization, polish, final packaged .app

## At every stage

- Compile, package, run and benchmark on this Mac. Fix errors yourself.
- Report real measured numbers. If you couldn't test something, say so.
- Do not continue while 1% lows are below 75 fps: profile with Unreal Insights, fix the bottleneck, re-test.
- No placeholder functions or "TODO" code. Commit each stage.
- Push straight to `main` of this private repository, no branches or pull requests. **(added)**
- Take screenshots, critique them honestly, and improve the weakest part.
