# Miku Dressing Room and PV Interaction 0.16.1

**Windows x64 · Steam build 11004484**

[Download (Releases)](https://github.com/BqCai/DivaDressingRoomInteraction/releases) · [简体中文说明](README.zh-CN.md)

Interact with characters **during PVs** in *Hatsune Miku: Project DIVA Mega Mix+*: grab and pose arms, legs, head, torso, hair and cloth, and poke the body with a finger. Freeze time with FreeCamVR while you interact. Also works in VR.

The release includes `Miku Interaction Stage` for dressing-room and desktop PV interaction. For PV camera lock, time freeze, and VR controllers, install [Zaknafein-rgb’s FreeCamVR](https://github.com/Zaknafein-rgb/DivaDressingRoomInteraction/releases/tag/Timestop_Interaction) separately.

## Install

1. Install [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader).
2. Unzip `Miku Interaction Stage` into the game’s `mods` folder. For PV camera lock and freeze, copy the `FreeCamVR` folder from the linked contributor release into the same folder. Include both entries if the loader uses a custom `priority` list.
3. For VR: install divaVR and its OpenXR runtime setup (Quest Link / Air Link / Virtual Desktop) as usual. FreeCamVR reads the controllers through the same OpenXR session.
   divaVR is **not included** here: it is a third-party mod distributed on Discord (https://discord.gg/lewddiva), without a license that allows redistribution. Get it there.
   Recommended divaVR setting together with FreeCamVR's default `vr_render_scale = 1.3` (in `divaVR/config.toml`; the original -50 is for render scale 1.0, scale it with the render scale):

   ```toml
   eye_offset = -65.0
   ```

Known conflicts: mods that replace the character render path (e.g. *X Song Pack*) stop the interaction from seeing the character; disable them. Face-mesh mods such as *Blushing Accessory* can tear when the face is deformed.

## Quick start (PV)

1. Start a PV. Press **F8** (FreeCamVR) to lock the camera onto a character; **T** switches to the next character.
2. Press **P** to freeze the scene (optional; everything also works while the PV plays).
3. Press **F6** to start interacting with the locked character. **F6** / **Esc** ends it.

## Controls

### FreeCamVR

| Keyboard | Quest | Action |
| --- | --- | --- |
| F8 | right A | camera lock on / off |
| T or F10 | right stick click | next character |
| P | right B | freeze / unfreeze time |
| W / S | left stick up / down | closer / farther |
| A / D | stick left / right | circle around the character |
| Space / Ctrl | Y / X | higher / lower |
| arrow keys | | turn / pitch |
| right mouse drag | | look around (desktop, off while interacting) |
| Z / X | | zoom; in VR: world scale bigger / smaller |
| F9 | | reset |

All keys can be changed in `FreeCamVR/config.toml`.

### Miku Interaction Stage

| Mouse / keyboard | VR | Action |
| --- | --- | --- |
| F6 | | start / stop interaction |
| F5 | | hide / show the guide |
| left drag on the body | grip (squeeze) | **grab**: forearm / shin = two-bone IK, upper arm / thigh = whole limb, head, hair / cloth chains, chest / back = lean, hips = pull the pelvis (feet stay planted) |
| right click | | toggle **poke** mode for the left button |
| left hold (poke mode) | trigger, fingertip on the skin | **poke**; drag to slide the dent; depth follows how far the fingertip goes in (VR) |

In VR the drawn hand sticks to whatever it grabs (it no longer sinks into the body when the limb cannot follow), and the poking finger stops at the bottom of the dent.

When FreeCamVR is locked on, only the selected character reacts. Without FreeCamVR, interaction defaults to the first available performer.

## Tuning the poke

`Miku Interaction Stage/config.toml`, section `[poke]`. Edit and save while interacting; changes apply within about a second. Every key is commented. The main ones:

| Key | Effect |
| --- | --- |
| `depth_mm` | full dent depth |
| `tip_radius_mm`, `finger_thickness_mm` | fingertip size / finger thickness (anti-clipping) |
| `fat_spread` | how soft and wide the dent is (fat pushing back) |
| `<part>_soft`, `<part>_radius_mm` | per body part: depth multiplier and reach (finger, hand, foot, breast, belly, chest, thigh, knee, shin, upper_arm, forearm, neck, cheek_mouth, eye_nose, skull, other) |
| `shear_max_mm`, `push_shear`, `shear_bulge` | skin carried by a dragging / oblique finger, pile-up ahead and stretch behind |
| `finger_angle_deg` | mouse poke: angle of the finger into the skin |
| `refine_edge_mm` | runtime subdivision of coarse meshes around the dent (0 = off) |

## Notes

- `MikuStage.log` (interaction) and `FreeCamVR.log` explain most problems: which joints were found, what was grabbed, poke timings.
- Costumes with unusual skeletons are handled through the motion skeleton and the costume's own parent links; if a part still stays behind, the log line `ex parents: …` / `actor items …` shows why.
- Freeze works with or without the High Frame Rate mod. Without it, the game's frame limiter would wait forever on the frozen clock; FreeCamVR detects that wait (the picture pauses for about a quarter of a second once) and gives that one call site real time. The log line `[freeze] rendering stalled … (real time)` shows it. If rendering still stops for 1.5 s, the freeze is released automatically.
- Build instructions: [BUILD.md](BUILD.md). FreeCamVR’s source is available from its author’s prerelease.

## Dressing-room preview

Enter an interactive preview from the dressing room in *Hatsune Miku: Project DIVA Mega Mix+*. The mod uses the current preview lighting, background, character models, and physics. It adds mouse gestures, outfit-specific actions, and persistent affinity. In this edition the toggle key is **F6** (was F8) and the guide toggle is **F5**.

### Requirements

| Component | Required for |
| --- | --- |
| Steam edition of *Hatsune Miku: Project DIVA Mega Mix+*, Windows x64, build **11004484** | All features. [Steam store](https://store.steampowered.com/app/1761390/Hatsune_Miku_Project_DIVA_Mega_Mix/) |
| DivaModLoader | All features. Install the loader in the game directory first. [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader) |

### Install and play

1. Exit the game. Download the ZIP linked above and extract the entire `Miku Interaction Stage` folder into the game's `mods` directory. Check for `mods/Miku Interaction Stage/config.toml` and `mods/Miku Interaction Stage/MikuStage.dll`. When updating, back up `affinity.ini`, `interaction-poses.ini`, and `interaction-settings`, then move the old mod directory out of `mods`. Restore your backups after installing the new version.
2. Start the game with DivaModLoader. If you use a custom `priority` list, include `Miku Interaction Stage`.
3. In Customization, select an outfit and choose **Preview**. With the game in the foreground, press **F6** to enter interaction mode.

Interaction mode uses Future Tone lighting and the dressing-room background. The game music is muted during interaction and restored on exit.

| Area | Controls |
| --- | --- |
| Crown | Hold and drag slowly to pat the character. Left and right move the head and shoulders. Drag up to push or down to pull. Hold still for about 0.7 seconds to grip. |
| Cheek | Hold and drag to pinch. Holding for about 1.2 seconds or pulling too far costs 1 affinity per press. Right-click or press **T** to switch to a light poke. |
| Nose | Tap the nose. Hold for about 0.4 seconds to pinch gently and lose 1 affinity. |
| Lips | Hold to kiss. |
| Chest | When the purple marker appears, hold and drag gently. The hand follows the outfit and the torso turns slightly. |
| Teto's default outfit hem | Click the pink hem to raise or lower it. Hold and drag one edge while it is raised to move that side. |

Press **F5** to toggle the control guide. Press **F6** or **Esc** to leave interaction mode. On Teto's default outfit, **F10** independently toggles the lower-right inset. The inset uses the game's lighting, color processing and bloom with its own low camera.

**Page Down** and **Page Up** cycle outfit poses. **Ctrl+Page Down** saves the current pose for the outfit. Exiting restores the entry pose. Without FreeCamVR, P and Shift+P also cycle poses and Ctrl+P saves. The ZIP includes the 274-outfit arcade pose index and `Install-Arcade-Poses.cmd`. Run it from the extracted mod folder to install motion data from your own game files. See the [arcade pose setup](BUILD.md#optional-arcade-outfit-poses--可选街机衣装姿势).

Slow head pats, sustained interaction and holding Teto's raised hem can increase affinity. The cap is **100**, and progress is saved in `affinity.ini`. Teto blushes and gives a shy smile while holding the pose.

To uninstall, move the `Miku Interaction Stage` folder out of `mods`. Back up `affinity.ini` to keep your progress.

### Outfit settings and character rigs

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

### Outfit extensions

An outfit extension can include [`source/OutfitExtension.h`](source/OutfitExtension.h) and register with `MikuInteractionSetOutfitCallback` from `MikuStage.dll`. The callback receives outfit entry, frame, and exit events. Use `outer_object` to dispatch by outfit. Register from the game thread, use the event data within the callback, and unregister on the same thread before unloading your DLL.

### FAQ

**F6 does nothing.** Confirm `config.toml` and `MikuStage.dll` are in `mods/Miku Interaction Stage`, the mod is enabled, and the game is on build 11004484. In Customization, open **Preview** for the outfit, focus the game window, and then press F6.

**F5 or F6 opens the game’s debug menu.** EnableDebugMode (Debug 3.0) uses those keys. Exclude it from the DivaModLoader priority list while using this mod.

**An imported outfit has fewer interactions.** Check the active outfit and its rig. The automatic fitting needs a compatible mesh and bones. Use **F7** or **Shift+F7** to inspect the settings for the active outfit or model.

### Build from source

Use Windows x64, PowerShell, and [Zig](https://ziglang.org/download/). From the repository root run:

```powershell
.\source\build.ps1
```

Pass `-Zig 'C:\path\to\zig.exe'` if Zig is outside `PATH`. The build writes `MikuStage.dll` to the repository root. See [BUILD.md](BUILD.md) for the build environment and files.

## License and credits

Thanks to [Zaknafein-rgb](https://github.com/Zaknafein-rgb/DivaDressingRoomInteraction/releases/tag/Timestop_Interaction) for the PV and VR interaction contribution. See [CHANGELOG.md](CHANGELOG.md) for details.

The original source, build tools, and documentation are available under the [MIT License](LICENSE), copyright © 2026 BqCai and contributors. This is an independent fan mod. The game and its assets, character rights, and third-party content remain with their respective rights holders. See [Copyright and third-party notices](THIRD-PARTY-NOTICES.md) for attributions and the scope of the license.

Report compatibility issues on [GitHub Issues](https://github.com/BqCai/DivaDressingRoomInteraction/issues). Include the game build, mod and loader versions, the outfit, and steps to reproduce. The [changelog](CHANGELOG.md) lists release changes.
