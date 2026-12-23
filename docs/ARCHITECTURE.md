# Architecture

| Location | Responsibility |
| --- | --- |
| `src/game` | x86 game DLL entry point, startup, renderer dispatch and the game-side VR bridge |
| `src/game/player` | First-person camera, tracked arms, body pose, visibility and clothing |
| `src/game/interaction` | Weapons, reloads, two-handed grips, item and body interaction, and inventory |
| `src/game/ui` | Native menus, prompts, wrist HUD, and in-game VR options |
| `src/render` | Game-side stereo capture and the D3D8, DXVK, On12, OpenGL and WGC paths |
| `src/host` | x64 Meta and OpenXR compositors, headset tracking, GPU frame consumers and recorder mirror |
| `src/launcher` | Win32 settings application, game discovery and launch. `settings/ui` is the local window implementation |
| `src/shared` | Settings and profiles, controller types, frame protocols and audio support used by more than one executable |
| `tools-renderer` | Renderer setup/recovery, pinned DXVK preparation, On12 build, and performance reporting |
| `installer`, `tests` | Packaging and regression checks |

`Hitman2VR.exe` adapts its Win32 controls to the launch model. Its adapter reads
and writes `vr.ini`, validates the game and headset route and invokes
`LaunchVR.exe`. Game-side settings are read independently. The settings
window depends on the adapter and shared types.

`LaunchVR.exe` selects the verified Steam or GOG game profile, applies the
renderer launch contract, and starts the game module and the selected VR host.
Each x64 host reads game frames and publishes controller and headset poses over
the versioned cross-process interfaces in `src/shared`. Both hosts share the
compositor and controller mapping. The OpenXR adapter connects that compositor
to the selected OpenXR runtime.

The package retains the original EXE and DLL names and the existing transport
layouts. Source includes cross a module through a path relative to `src`. Use
fixture pairs for protocol changes and the settings foundation tests for changes
to configuration or launch selection.
