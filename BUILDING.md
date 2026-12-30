# Building on Windows

Install Visual Studio 2022 C++ Build Tools with CMake 3.26 or later and a Windows SDK. Run `Build.ps1 -RunTests` in PowerShell to compile x64 Release binaries and run all four offline suites. The standard build includes 6DOF weapon tracking, aiming and effects with built-in calibration. No developer flags are required. The pinned dependency trees in `third_party` allow building without fetching sources.

Copy `out/build/Release/BF2VR.dll` and `out/build/Release/Loader.exe` into a mod folder with `EnableHudAnchors.flag`, `HudTransform.hlsl`, `HudScale.txt`, `MarkerProjectionMode.txt`, `MenuScale.txt`, `WorldUnitsPerMeter.txt`, `TurnSpeed.txt`, and `HorizontalScale.txt`. See the README for use. The build script and offline tests do not launch the game.

## Developer diagnostics

Run `./Build.ps1 -Diagnostics -RunTests` to build in `out/build-diagnostics/Release`.
For manual CMake builds use a separate build tree with `-DBF2VR_DIAGNOSTICS=ON`.
This enables camera pose traces, stereo comparisons, desktop HUD and marker inspection,
controller tracing, experimental projection controls and timing logs. Keep this build
separate from releases. Normal builds use `out/build/Release` with diagnostics off.
