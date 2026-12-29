# Neon district

This is the brief of 29 December 2026. Later decisions are worked in and marked **(changed)** or **(added)**. The biggest change came the same evening: real ray-traced light like in Cyberpunk 2077, at 1080p with at least 45 fps, and three big missions.
`PLAN.md` has the budgets, tests, risks and current status. Read it before starting work.

Build me an original open-world action/driving game for macOS in Unreal Engine 5. Work as lead engine programmer, technical artist and game designer.

## Target machine

Mac mini M6: 12-core CPU, 12-core GPU, 16GB unified memory, 153GB/s. I build and play on this same machine.

## Hard rule: performance

- 1% lows of 45 fps or higher (22.2 ms per frame) at 1080p output. Aim for a 60 fps average. **(changed: was 75 and 90 fps, before ray tracing)**
- 1080p is the only mode that matters. **(changed: there was a 4K mode)**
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
- Hardware ray tracing on: Lumen for bounced light and reflections, MegaLights so that every lamp casts a ray-traced shadow. Path tracing off. **(changed: all of it was off)**

## Test these, then choose by measured frame time

**(changed)** Ray tracing decides most of this: Nanite, no shadow maps, Lumen with hardware ray tracing, TSR. What is left to test is how fine each of them runs. `Config/DefaultScalability.ini` holds the result.

- Nanite + Virtual Shadow Maps vs. normal LODs + cascaded shadow maps
- Software Lumen vs. no Lumen with reflection captures and SSR
- TSR vs. TAAU upscaling, from about 60-70% screen percentage
- MetalFX only if a plugin proves stable on my exact engine version

## World

One dense district of about 1 km x 1 km. Quality over size.

- The streets, terrain and building shapes come from the official open 3D model of Shibuya (PLATEAU). Names, shops, signs and logos are invented. The district is called Amagiri. **(added)**
- The whole district loads at the start instead of streaming, because it fits into memory. Python scripts place everything. **(changed: was World Partition, HLOD and PCG)**
- Strict texture streaming pool; precache PSOs to avoid shader stutter
- Pooled traffic and pedestrians, simplified AI at distance
- Day/night cycle and weather only after rainy night hits 45 fps **(changed: was 75)**

## Gameplay

- Third-person on-foot movement with a smooth camera
- Enter/exit cars, Chaos Vehicles, arcade-realistic handling, 3 distinct vehicles
- Traffic, pedestrians, a wanted/chase system
- 3 big missions, minimap, save/load, pause and settings menus **(changed: were short)**
- Keyboard/mouse and controller support via Enhanced Input

## Assets

Procedural, CC0, or free Fab/Epic assets whose license allows this use. Give me a shopping list with sizes and I will download them. Record sources and licenses in CREDITS.md. Keep textures at 2K or below unless you can justify more.

## Build order

**(changed)** Stages 2 to 7 are built in one go in the night to 30 December. Before that, the work stopped after each stage so that I could play it.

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
- Do not continue while 1% lows are below 45 fps **(changed: was 75)**: profile with Unreal Insights, fix the bottleneck, re-test.
- No placeholder functions or "TODO" code. Commit each stage.
- Push straight to `main` of this private repository, no branches or pull requests. **(added)**
- Take screenshots, critique them honestly, and improve the weakest part.
