# BF2VR Improved 0.4.0

An unofficial VR mod for Star Wars Battlefront II (2017), for **offline** Arcade and Instant Action. *If you use this mod online then you risk a ban.*

## Requirements and setup

- Battlefront II with these settings: DirectX 12 off, TAA High, and Borderless window mode.

- Microsoft Visual C++ 2015–2022 Redistributable for x64.

1. Extract `BF2VR-0.4.0-win64.zip` into a fresh folder. Keep all the extracted files together.

2. Start your OpenXR runtime and enter an offline match.

3. Face forward for calibration, run `Loader.exe` and press Enter when prompted.

**To finish playing, close Battlefront normally.** Pressing End to disable VR can freeze the frame as the original window size returns. Restart Battlefront before loading the mod again.

## Quest controller mappings

Quest controls use the game’s default keyboard and mouse bindings. If you’ve remapped those controls, the actions below may differ.

| Quest control | Action |
| - | - |
| Left stick | Move in eight directions at a fixed speed |
| Right stick | Look |
| Left trigger | Aim / zoom |
| Right trigger | Fire in gameplay / click in Battlefront menus |
| Both triggers together | Vent / reload |
| Right A | Jump |
| Right B | Crouch |
| Left X | Left ability |
| Left Y | Right ability |
| Left X + Y | Middle ability |
| Left stick click | Click while moving forward to sprint. Click again or stop moving forward to cancel. |
| Right stick click | Tap to switch shoulders / hold to switch first or third person |
| Left grip | Open or close the pause menu |

## F7 options overlay

Press **F7** to open or close the overlay, use the arrow keys to highlight and change a setting. Press **R** to reset just the highlighted setting to its default.

If the world looks too narrow, increase the horizontal scale, and if you see a black strip at the edge of your view, try adjusting camera FOV.

## Known issues

- **‘END’ can freeze the frame** when the game window returns to its original size.

- Objective and player markers may become temporarily offset during gameplay.

## Troubleshooting and removal

The local log is in `Documents/BF2VR/BF2VR.txt`. The loader injects a DLL into the running game and security software may flag that behavior. Source is included for review. Treat logs and crash dumps as private before sharing them. To remove the mod, close the game and delete its extracted folder.

## Source and validation

The corresponding source and pinned dependencies are in `BF2VR-0.4.0-source.zip`.

## Credits

Original BF2VR by Ethan Porcaro (IfanSnek). Maintenance and packaging used OpenAI Codex. BF2VR is licensed under GPL-3.0-or-later. See `LICENSE` and the dependency notices for third-party attribution.

[Original BF2VR project](https://github.com/IfanSnek/BF2VR)
