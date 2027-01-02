<p align="center"><img src="Docs/logo.png" alt="AMAGIRI, Night Courier, in pink and blue neon letters" width="640"></p>

# Amagiri Night Courier

An open-world action and driving game for macOS, made with Unreal Engine 5. You play a courier in Amagiri, a rainy neon district of about 1 km × 1 km, on foot and by car.

> **Full version for the Mac**, with three main missions. [Download the game](https://github.com/demirduyulur/amagiri-night-courier/releases/latest) (1.15 GB). You need a Mac with Apple silicon and macOS 14 or newer.
>
> macOS blocks it the first time. Open **System Settings > Privacy & Security** and click **Open Anyway**.

## What's in it

- A dense city at night, with rain, wet roads and ray-traced light and reflections
- Cars to drive, from the Kitsune GT sports car to a taxi and a small van
- Traffic, pedestrians and police who chase you
- Three story missions, with checkpoints
- A minimap, a city map, saved games and settings
- Keyboard and mouse, or a controller

## Missions

| Mission | What happens |
| --- | --- |
| **Red Umbrella** | Find a woman without a name in a crossing full of umbrellas, and collect a case that must not go over the net |
| **Blackout** | Cut three power boxes under the eyes of the guards, then copy the evidence while the city is dark |
| **Tail Lights** | Follow the silver car of a director who drives alone every night, without getting too close |

## Controls

| Key | On foot | In a car |
| --- | --- | --- |
| W A S D or arrows | Move | Gas, brake, steer |
| Mouse | Look around | Look around |
| E | Use, get into a car | Get out |
| Space | Jump | Handbrake |
| Shift | Sprint | |
| C | Sneak | Bumper camera |
| F | Light on or off | Light on or off |
| H | | Horn |
| M | Map | Map |
| Esc | Pause | Pause |

Press O to show or hide the performance overlay.

## Performance

The goal is at least 45 fps in the slowest moments at 1080p. Measured on 29 December 2026 with a packaged build on a Mac mini M6 with 16 GB:

| Average | 1% low | Memory |
| --- | --- | --- |
| 60.4 fps | 52.6 fps | 5.88 GB |

The picture is rendered at 1280 × 720 and upscaled to 1080p. The game has changed a little since this test.

## Build it yourself

You need a Mac with Apple silicon, Unreal Engine 5.8, the full Xcode and [Git LFS](https://git-lfs.com). The city files are about 1.3 GB.

```sh
git lfs install
git clone https://github.com/demirduyulur/amagiri-night-courier.git
cd amagiri-night-courier
bash stage0/check.sh
bash Tools/bench.sh --build-only
```

`check.sh` compares your Mac with what Unreal needs and changes nothing. `bench.sh` builds the game and prints where the finished app is.

### Windows (not tested yet)

The project is prepared for Windows, but nobody has built it there so far. You need Windows 11, a graphics card with hardware ray tracing, Unreal Engine 5.8, Git LFS, and Visual Studio with the workload "Game development with C++".

Clone the project as above, then double-click `Tools\build-windows.bat`. The finished game ends up in `Packaged\Windows`.

Plans and technical notes are in [PLAN.md](PLAN.md).

## Credits

The streets and building shapes come from the open 3D city model of Shibuya by Project PLATEAU, and were changed for the game. All names, shops, signs and logos are invented. Every source and its license is listed in [CREDITS.md](CREDITS.md).

Built with the help of [Claude Code](https://claude.com/claude-code).
