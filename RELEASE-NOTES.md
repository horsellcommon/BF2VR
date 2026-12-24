# BF2VR Improved v0.3.2 — Compatibility hotfix

Restores VR startup and head tracking after the Battlefront II update that broke v0.3.1. For offline Arcade and Instant Action only.

## What changed

- Updated renderer and camera support. Camera FOV now defaults to 105° and can be adjusted from 90° to 115° with F7.

- Restored Quest gameplay controls through the default keyboard and mouse bindings (Will be changed in the future for smoother gameplay when using controllers). Left-stick movement is eight-directional at a fixed speed.

## Known issues

- Headset image looks absolutely terrible at the moment.

- Unable to vent weapon using controllers.

- Objective and player HUD markers may stray from their fixed position temporarily during gameplay.

## Installation

Extract `BF2VR-0.3.2-win64.zip` into a fresh folder. Use DirectX 11, TAA High and Borderless mode. Start OpenXR, enter an offline match, face forward and run `Loader.exe`. Press Enter when prompted. Restart the game before loading the mod again.

Source and pinned dependencies are in `BF2VR-0.3.2-source.zip`.
