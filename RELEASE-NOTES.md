# Alpha 3 (0.1.0.3)

## Changes since Alpha 2 RC1

- Physical reloads now use detachable magazines, individual shells and revolver rounds. Live shells stay in unfired barrels. Restarting a mission refreshes magazine models.
- A duplicate firearm can supply the first rounds of a new ammunition type. Two holstered rifles stay in place when both hands contribute spare magazines.
- Improved two-handed support, scope transitions, hand alignment and first-person camera recovery after scripted actions and body dragging.
- Extended the Direct3D draw list for dense views such as the church tower in Kirov Park. Both submission paths use the additional capacity.
- Added the Original (Windows Graphics Capture) launch helper to the installer. The settings window also offers Original, DXVK, OpenGL and On12.
- The launcher, both VR hosts, game module, tests and installer sources are now available under MIT. Third-party licenses are included.

## Installing

Use the **Setup.exe** asset with a supported Steam or GOG installation. Close the launcher, game and VR host before updating. Existing settings are preserved. A fresh install starts with Auto, Original and physical reloads enabled. Cheats and mission selection are off.

The **Source.zip** asset is for developers. See **SHA256SUMS.txt** for the installer and source archive checksums. This is a preview release. Performance and compatibility vary by headset, runtime and GPU.
