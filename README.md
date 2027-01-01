# BF2VR 0.6.0

An unofficial VR mod for Star Wars Battlefront II (2017), for **offline** Arcade and Instant Action. *If you use this mod online then you risk a ban.*

## Requirements and setup

- Battlefront II with these settings: DirectX 12 off, TAA High, and Borderless window mode.

- Steam overlay AND EA overlay disabled (Helps mitigate crashes).

- Microsoft Visual C++ 2015–2022 Redistributable for x64.

1. Extract `BF2VR-0.6.0-win64.zip` into a fresh folder. Keep all the extracted files together.

2. Start your OpenXR runtime and enter an offline match.

3. Face forward for calibration, run `Loader.exe` and press Enter when prompted.

Pressing End to disable VR and return to flatscreen. Restart Battlefront before loading the mod again.

## Physicalised Inventory System - Controls

You've now got **disembodied floating hands**!
To equip your weapon, just reach over your right shoulder and grip to equip it. Abilities likewise are located on your left hip, chest, and right hip.

Quest controls use the game’s default keyboard and mouse bindings, and I'm hoping to phase most of these out as the inventory system develops. If you’ve remapped those controls, the actions below may differ.

| Quest control | Action |
| - | - |
| Left stick | Move |
| Right stick | Look |
| Left trigger | Aim / zoom |
| Right trigger | Fire in gameplay / click in Battlefront menus |
| Right A | Jump |
| Right B | Crouch |
| Left stick click | Sprint |
| Right stick click | Tap to switch shoulders / hold to switch first or third person |

## F7 options overlay

Press **F7** to open or close the overlay, use the arrow keys to highlight and change a setting. Press **R** to reset just the highlighted setting to its default.

If the world looks too narrow, increase the horizontal scale, and if you see a black strip at the edge of your view, try adjusting camera FOV.

## Known issues

- Objective and player markers may briefly drift during gameplay.
- VR pointer can sometimes go absolutely mental when pointing towards the top or bottom of the screen. A workaround for this atm is to switch back to mouse to interact with menus.
- Title will sometimes crash when switching maps.
- Floating hands look weird when activating certain class abilities, will fix in an upcoming release.
- Some class abilities such as the scan dart do not track properly 6DOF as yet.

## Troubleshooting and removal

The loader injects a DLL into the running game and security software may flag that behavior. Source is included for review. To remove the mod, close the game and delete its extracted folder.

## Source and validation

The corresponding source and pinned dependencies are in `BF2VR-0.6.0-source.zip`.

## Credits

Original BF2VR by Ethan Porcaro (IfanSnek). Maintenance and packaging used OpenAI Codex. BF2VR is licensed under GPL-3.0-or-later. See `LICENSE` and the dependency notices for third-party attribution.

[Original BF2VR project](https://github.com/IfanSnek/BF2VR)
