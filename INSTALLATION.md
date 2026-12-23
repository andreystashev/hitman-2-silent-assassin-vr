# Installation and updates

## Supported game builds

Use your own installed PC copy of **Hitman 2: Silent Assassin (2002)**. The installer and launcher verify `hitman2.exe` before enabling the game-specific hooks.

| Build | Supported executable SHA-256 |
| --- | --- |
| Steam, App 6850 | `f85765f1b36734165fc22122050ca39ca1b8873f9b2d430b50a8271cde5d5136` |
| Supported GOG PC build | `d885070dca88972a31e0c3eea298ae5c51a6e597350832a7dca2d1b2bbd1a621` |

A store/version label alone is insufficient. Modified executables, alternative releases and patches that change game or renderer code may be incompatible. Unknown builds are rejected. The mod does not supply an executable, original renderer or game assets.

## First launch

1. Install the original PC game and run it once. Close it before installing the mod.
2. Connect a PC VR headset and start the appropriate runtime. Use Windows 10 or 11.
3. Run `Hitman2VR-Alpha3-Setup.exe`. Check the detected executable or browse to `hitman2.exe`. Install the mod in a separate writable folder.
4. Open **Hitman 2 VR Settings**. Choose your connection and **Save & play**. The Play shortcut uses your saved configuration.

| Connection | Use with |
| --- | --- |
| Auto | Prefer the installed Meta runtime, otherwise use OpenXR |
| Meta | Quest Link or Air Link |
| VDXR | Virtual Desktop with VDXR |
| SteamVR | SteamVR or Steam Link |
| OpenXR | The active OpenXR runtime or a selected runtime JSON |

## Game renderer

Choose a renderer in **Modifiers**. Start with Original. Close the game and VR host before switching.

| Renderer | Requirements and behavior |
| --- | --- |
| Original | The game's Direct3D renderer and standard capture path |
| Original (DirectX 8 + Windows Graphics Capture) | Windows capture of the game window. Keep it visible. |
| DXVK | A compatible Vulkan driver and the included DXVK wrappers |
| OpenGL | The original RenderOpenGL.dll. Some scenes have visual or performance issues. |
| On12 | D3D9On12, x86 D3DX9_43 and compatible GPU sharing. The launcher checks prerequisites. |

Keep the renderer folders with the launcher. Temporary renderer changes are restored after exit. If an On12 session is interrupted, close the game and host before running `Restore-Hitman2-On12.cmd`.

## Updating or uninstalling

Close the settings app, game and VR host. Run the new installer over the previous installation. It preserves `vr.ini`. Moving to another folder copies recognized settings and removes verified, unchanged old files after installation. Recordings and unrecognized files stay in the old folder.

Uninstall through Windows Settings. The uninstaller leaves your configuration, recordings and game saves in place. For the optional recorder, install Python 3 and FFmpeg and see [Controls](CONTROLS.md).
