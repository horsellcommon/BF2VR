# BF2VR Improved 0.3.2

An unofficial VR mod for Star Wars Battlefront II (2017), for **offline** Arcade and Instant Action. *If you use this mod online then you risk a ban.*

## Requirements and setup

- Battlefront II with these settings: DirectX 12 off, TAA High, and Borderless window mode.

- Microsoft Visual C++ 2015–2022 Redistributable for x64.

Keep the extracted mod files together in their own folder. Start your OpenXR runtime and enter an offline match. Face forward, run `Loader.exe`, and press Enter at its prompt. Press End to disable the mod. Restart Battlefront before loading the DLL again.

## Quest controller mappings

Quest controls use the game’s default keyboard and mouse bindings. If you’ve remapped those controls, the actions below may differ.

| Quest control | Action |
| - | - |
| Left stick | Move in eight directions at a fixed speed |
| Right stick | Look |
| Left trigger | Aim / zoom |
| Right trigger | Fire in gameplay / click in Battlefront menus |
| Right A | Jump |
| Right B | Crouch |
| Left X | Left ability |
| Left Y | Right ability |
| Left X + Y | Middle ability |
| Left stick click | Click while moving forward to sprint. Click again or stop moving forward to cancel. |
| Right stick click | Tap to switch shoulders / hold to switch first or third person |
| Left grip | Open or close the pause menu |

## F7 options overlay

Press F7 to open or close the overlay during gameplay. Use Up/Down to select, Left/Right arrow keys to change a value, and Enter to select. **Some** of these settings are defunct or will become defunct as the project matures and will be removed in a future release.

Camera FOV defaults at 105°. You can adjust it during play if you happen to see a black strip at the edge of your view.

You can adjust world units per metre, menu size, gameplay HUD size, projection render scale (Absolutely useless.), sharpening, and crosshair/marker anchoring.

## Known Issues

- Headset image looks absolutely terrible at the moment.

- Unable to vent weapon using controllers.

- Objective and player HUD markers may stray from their fixed position temporarily during gameplay.

## Troubleshooting and removal

The local log is in `Documents/BF2VR/BF2VR.txt`. The loader injects a DLL into the running game and security software may flag that behavior. Source is included for review. Treat logs and crash dumps as private before sharing them. To remove the mod, close the game and delete its extracted folder.

## Source and validation

The corresponding source and pinned dependencies are in `BF2VR-0.3.2-source.zip`.

## Credits

Original BF2VR by Ethan Porcaro (IfanSnek). Maintenance and packaging used OpenAI Codex. BF2VR is licensed under GPL-3.0-or-later. See `LICENSE` and the dependency notices for third-party attribution.

[Original BF2VR project](https://github.com/IfanSnek/BF2VR)
