# Miku Dressing Room Interaction

**v0.13.8 · Windows x64 · Steam build 11004484**

[Download the install ZIP](https://github.com/BqCai/DivaDressingRoomInteraction/releases/download/v0.13.8/Miku-Dressing-Room-Interaction-0.13.8.zip) · [Release notes](https://github.com/BqCai/DivaDressingRoomInteraction/releases/tag/v0.13.8) · [简体中文说明](README.zh-CN.md)

Enter an interactive preview from the dressing room in *Hatsune Miku: Project DIVA Mega Mix+*. The mod uses the game's Future Tone lighting, background, character models, and physics. It adds mouse gestures, outfit-specific actions, and persistent affinity.

## PV edition (`timestop-interaction` branch)

This branch also lets you interact with characters **during PVs**. It needs the FreeCamVR mod (distributed separately): lock the camera onto a character with **F8**, optionally freeze the scene with **P**, then press **F6**.

| Mouse | Action |
| --- | --- |
| Left drag on the body | Grab: arms and legs (IK), head, hair and cloth chains; chest / back leans the torso; hips pull the pelvis with the feet planted |
| Right click | Toggle poke mode; then hold the left button to poke |

Poke feel (depth, softness per body part, fat push-back, mesh subdivision) is set in the `[poke]` section of `config.toml` and reloads while playing. The on-screen guide language is set in `[guide]` (`en`, `zh` or `both`). Only the character FreeCamVR is locked onto reacts. Also works in VR.

## Requirements

| Component | Required for |
| --- | --- |
| Steam edition of *Hatsune Miku: Project DIVA Mega Mix+*, Windows x64, build **11004484** | All features. [Steam store](https://store.steampowered.com/app/1761390/Hatsune_Miku_Project_DIVA_Mega_Mix/) |
| DivaModLoader | All features. Install the loader in the game directory first. [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader) |

## Install and play

1. Exit the game. Download the ZIP linked above and extract the entire `Miku Interaction Stage` folder into the game's `mods` directory. Check for `mods/Miku Interaction Stage/config.toml` and `mods/Miku Interaction Stage/MikuStage.dll`. When updating, back up `affinity.ini` and `interaction-settings`, then move the old mod directory out of `mods`. Restore your backups after installing the new version.
2. Start the game with DivaModLoader. If you use a custom `priority` list, include `Miku Interaction Stage`.
3. In Customization, select an outfit and choose **Preview**. With the game in the foreground, press **F6** to enter interaction mode.

Interaction mode uses Future Tone lighting and the dressing-room background. The game music is muted during interaction and restored on exit.

| Area | Controls |
| --- | --- |
| Crown | Hold and drag slowly to pat the character. Left and right move the head and shoulders. Drag up to push or down to pull. Hold still for about 0.7 seconds to grip. |
| Cheek | Hold and drag to pinch. Right-click or press **T** to switch to a light poke. |
| Lips | Hold to kiss. |
| Chest | When the purple marker appears, hold and drag gently. The hand follows the outfit and the torso turns slightly. |
| Teto's default outfit hem | Click the pink hem to raise or lower it. Hold and drag one edge while it is raised to move that side. |

Press **F5** to toggle the control guide. Press **F6** or **Esc** to leave interaction mode. On Teto's default outfit, **F10** independently toggles the lower-right inset. The inset uses the game's lighting, color processing and bloom with its own low camera.

Slow head pats, sustained interaction and holding Teto's raised hem can increase affinity. The cap is **100**, and progress is saved in `affinity.ini`. Teto blushes and gives a shy smile while holding the pose.

To uninstall, move the `Miku Interaction Stage` folder out of `mods`. Back up `affinity.ini` to keep your progress.

## Outfit settings and character rigs

Compatible outfits for Miku, Luka, MEIKO, Teto and Haku are fitted automatically. The mod derives contact points from the outfit mesh. When it cannot locate a compatible contact surface, the other available gestures still work.

| Shortcut in outfit preview | File |
| --- | --- |
| **F7** | Opens `outfit-settings.ini` for the current outfit. |
| **Shift+F7** | Opens `character-rig.ini` for the current character model. |

These files are saved under `interaction-settings`. The `settings-examples` folder contains bilingual examples. Blank fields use automatic fitting. Save and re-enter interaction mode to apply your changes.

Older settings in Chinese-named folders still load. If an older file exists, the first use of the shortcut copies its saved values into the new English-named file. Use that shortcut for future edits.

- `ClothPercent` accepts 0–150. Set it to 0 to disable local cloth movement.
- `FacingPercent` accepts 15–95. Lower values allow contact at a steeper angle.
- `ChestBasis`, `ClothLeft` and `ClothRight` accept bone names from your model. Use `none` for a cloth bone to disable movement on that side.

Outfit-level bone settings take precedence over character-level settings. Existing `interaction-rigs.ini` entries are supported as defaults for the matching outfit or rig.

## Outfit extensions

An outfit extension can include [`source/OutfitExtension.h`](source/OutfitExtension.h) and register with `MikuInteractionSetOutfitCallback` from `MikuStage.dll`. The callback receives outfit entry, frame, and exit events. Use `outer_object` to dispatch by outfit. Register from the game thread, use the event data within the callback, and unregister on the same thread before unloading your DLL.

## FAQ

**F6 does nothing.** Confirm `config.toml` and `MikuStage.dll` are in `mods/Miku Interaction Stage`, the mod is enabled, and the game is on build 11004484. In Customization, open **Preview** for the outfit, focus the game window, and then press F6.

**An imported outfit has fewer interactions.** Check the active outfit and its rig. The automatic fitting needs a compatible mesh and bones. Use **F7** or **Shift+F7** to inspect the settings for the active outfit or model.

## Build from source

Use Windows x64, PowerShell, and [Zig](https://ziglang.org/download/). From the repository root run:

```powershell
.\source\build.ps1
```

Pass `-Zig 'C:\path\to\zig.exe'` if Zig is outside `PATH`. The build writes `MikuStage.dll` to the repository root. See [BUILD.md](BUILD.md) for the build environment and files.

## License and credits

The original source, build tools, and documentation are available under the [MIT License](LICENSE), copyright © 2026 BqCai and contributors. This is an independent fan mod. The game and its assets, character rights, and third-party content remain with their respective rights holders. See [Copyright and third-party notices](THIRD-PARTY-NOTICES.md) for attributions and the scope of the license.

Report compatibility issues on [GitHub Issues](https://github.com/BqCai/DivaDressingRoomInteraction/issues). Include the game build, mod and loader versions, the outfit, and steps to reproduce. The [changelog](CHANGELOG.md) lists release changes.
