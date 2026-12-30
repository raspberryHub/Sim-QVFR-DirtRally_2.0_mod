# DiRT Rally 2.0 for Sim-QVFR

**English** | [Deutsch](README.de.md)

Unofficial community mod for [Sim-QVFR](https://github.com/Williem3/Sim-QVFR): Quad View with eye tracking and a view crop for DiRT Rally 2.0 in VR.

**Experimental.** The periphery is drawn at a reduced resolution, with a sharp focus area that follows your eyes, plus the view crop. Known limits are listed below.

## Requirements

- [Sim-QVFR](https://github.com/Williem3/Sim-QVFR) 2.0.6 or newer
- OpenComposite: its `openvr_api.dll` replaces the one in the game's folder. Neither Sim-QVFR nor this mod includes it. Back up the original first. The launcher's launch checks show whether the right file is in place and link to a guide.
- Start the game from the Sim-QVFR launcher, not from Steam
- No known anti-cheat service running, including those of other games (PunkBuster's `PnkBstrA`, for example). Otherwise Sim-QVFR won't load unsigned mods.

## Installation

1. Download `sqvfr-mod-dirtrally2-<version>.zip` from the [latest release](https://github.com/raspberryHub/Sim-QVFR-DirtRally_2.0_mod/releases/latest) and don't unpack it. "Source code" is only the source.
2. Drop the zip on the Sim-QVFR launcher's window and approve the mod there.
3. Set the crop, periphery resolution and focus density, then start the game from the launcher.

The launcher finds new versions under **Settings › Mods** (Check for Updates). The mod isn't signed, so you approve each new version again. To report a problem, use **Get help › Report an issue…** in the launcher.

## Mode

In the mod's settings, applies from the next game start:

| Mode | What it does |
| --- | --- |
| Quad View (default) | Periphery at the periphery resolution, a sharp focus area follows your gaze, the view crop applies too |
| View crop | The crop from the "View crop" page, fully sharp |
| Periphery only | Test: the crop at the periphery resolution (`periphery_scale`), blurred everywhere |
| Original | As without the mod, for comparison |

Set the crop, periphery resolution and focus density before starting the game.

### Sharpening

Under **Picture › Resolution** or in the headset menu, applies at once. It sharpens only the focus area in Quad View mode and fades out towards its edge. 0% is off. Start low (around 10%): too much makes fine foliage and fences shimmer. Sim-QVFR's colour correction is available as well.

### Shape of the focus area

Under **Picture › Foveation** or in the headset menu, applies at once. With rounded corners or a custom shape, the game skips the pixels outside the shape. That saves GPU time, how much depends on the scene. A plain rectangle has nothing to save.

### Limits of the focus area

- The game computes sun shadows there at the focus area's resolution. Ambient shadows and track surface details (tyre marks, for example) are upscaled from the periphery: clean edges on objects, but no extra detail in the shadow itself. Reflections have the periphery's resolution.
- The two eyes' focus areas meet at the point you look at, in the nearby cockpit too. The distance comes from the game's depth (outside world and cockpit).
- The mod derives exposure and colours from the finished eye image. It carries over haze and glow only broadly, without fine detail.
- On-screen displays stay as sharp as the periphery.
- Every draw call of the scene runs twice, which costs CPU time.

## Performance overlay

Turn it on or off with the overlay key set in the launcher (**Headset › Hotkeys**, Ctrl+Alt+P by default). In Quad View mode the focus area's size applies at once, the resolutions from the next game start.

## Troubleshooting

**Analysis:** In the mod's settings (**Record analysis**), off by default. When on, it logs every few seconds how the game builds a frame. It changes nothing in the picture.

**Burst capture:** In Quad View mode, press Ctrl+Alt+B: six consecutive frames of the left eye, with the steps in between, go to `games/dr2/logs/captures/burst-…` in the Sim-QVFR folder (about 250 MB). One sound at the start, another when everything is written. The game pauses briefly.

## Building it yourself

Only needed if you want to change the mod. To play, the zip from the release is all you need.

Requires Visual Studio 2022 (C++) and CMake. The SDK is in `sdk/`.

```
cmake -S mod -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
cmake --build build --config Release --target release
```

The last command puts the finished zip in `releases/`. The tests run without the game.

## Notes

- The mod works at the D3D11 level only and changes neither the game's code nor its memory.
- Online play is at your own risk: anti-cheat systems may react to any tool in the game's process.
- Recorded shaders and images come from the game. They don't belong in this repository or in problem reports.
- Not a product of Codemasters or EA, and not affiliated with them.

## Licence

[MIT](LICENSE). The SDK in `sdk/` has its [own MIT licence](sdk/sqvfr-sdk-2.0.6/LICENSE), and the OpenXR headers in it are under [Khronos' licences](sdk/sqvfr-sdk-2.0.6/licenses/).
