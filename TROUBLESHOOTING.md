# Launch and connection checks

Start Steam and make sure the official game starts normally before using VR.
Select the actual installed hitman2.exe; renamed or modified executables are
rejected because the mod uses verified game-specific hooks.

Steam can wait for a launch confirmation before opening the game, especially
when SteamVR is active. Check Steam on the monitor and in the headset, and
respond to its confirmation. The launcher reports this wait rather than
silently starting a second game. If the game opens after the launcher's timeout,
close that instance and start it again through Hitman2VR.exe.

If the headset receives no frames, check the selected connection and confirm
that its PC runtime is installed and the headset is connected. Automatic prefers
the installed Meta runtime; choose SteamVR or VDXR explicitly when using them.
A custom OpenXR runtime can be selected without changing global registration.


Original and DXVK require the game's original RenderD3D.dll. OpenGL is an
experimental alternative. Renderer trials restore their temporary changes when
the game exits. Do not switch a renderer while the game or VR host is running.

The game controls its resolution. If fullscreen startup reports that Direct3D
cannot create a device, a tested workaround is Window 1 in the game's hitman2.ini.
The transport supports frames up to 8192x8192 per eye, but this does not guarantee
that the original game, driver and selected runtime can run every display mode.

For windowed DXVK, d3d9.presentInterval = 0 in the game's dxvk.conf disables its
presentation synchronization. Preserve any other settings in an existing file.

Logs and status files are written beside the mod. Show-Hitman2VR-Performance.cmd
summarizes recorded performance. Compare the same scene and resolution.

On12 GPU: if the prerequisite check fails, its diagnostic names the unavailable
component. Select Original to use the existing renderer. On12 scene transport
falls back to CPU for menus, optics, unsupported formats or unavailable sharing.


## Reporting an issue

Include the mod version, Steam or GOG edition, mission, connection, GPU, renderer and steps to reproduce the issue. Check Hitman2VR.log and Hitman2VRHost.log in the mod folder. Remove personal paths and device details before sharing excerpts. Keep memory dumps and game files private.
