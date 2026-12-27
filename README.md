# Hitman 2: Silent Assassin VR

**[Download Alpha 4 for Windows](https://github.com/andreystashev/hitman-2-silent-assassin-vr/releases/download/alpha-4/Hitman2VR-Alpha4-Setup.exe)** · [Release notes](RELEASE-NOTES.md) · [Source ZIP](https://github.com/andreystashev/hitman-2-silent-assassin-vr/releases/download/alpha-4/Hitman2VR-Alpha4-Source.zip) · [All releases](https://github.com/andreystashev/hitman-2-silent-assassin-vr/releases)

An unofficial PC VR mod for **Hitman 2: Silent Assassin (2002)**. Play the original campaign in stereo with head tracking, motion-controlled hands and the game's own missions, AI and save system. You need a supported Steam or GOG copy.

Support development on Boosty with a **[one-time donation](https://boosty.to/andreystashev/donate)** (no subscription required) or a [monthly subscription](https://boosty.to/andreystashev).

## What you can do in VR

- Lean around cover, aim with either hand and steady a long gun by gripping the fore-end.
- Carry a long gun on each shoulder. Pick up weapons, swap hands and collect ammunition from duplicates.
- Eject and insert magazines, operate the charging handle and load individual shotgun shells or revolver rounds.
- Use the wrist inventory, contextual actions, map and briefing. Health and ammunition indicators follow your hands.
- Record a first-person video with the optional recorder.

## Install and play

1. Start the original game once, then close it. Connect your headset to the PC.
2. Run `Hitman2VR-Alpha4-Setup.exe`. Check the detected `hitman2.exe` and install the mod in a separate folder.
3. Open **Hitman 2 VR Settings**, choose a connection and select **Save & play**. Start with **Original** as the renderer.

Choose **Meta** for Quest Link, **VDXR** for Virtual Desktop, **SteamVR** for Steam Link or **OpenXR** for the active OpenXR runtime. **Auto** prefers an installed Meta runtime. Renderer choice is independent of the headset connection.

[Installation and updates](INSTALLATION.md) · [Controls](CONTROLS.md) · [Troubleshooting](TROUBLESHOOTING.md) · [Known issues](KNOWN-ISSUES.md)

## Source and support

The repository contains the game module, Windows settings app, launcher, Meta and OpenXR hosts, installer and tests. [Build from source](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Run tests](tests/README.md)

[Report a bug](https://github.com/andreystashev/hitman-2-silent-assassin-vr/issues) with the mission, game edition, headset, connection, renderer and steps to reproduce it. Remove personal paths from logs before posting.

The original mod code and documentation use the [MIT license](LICENSE). Dependencies retain their [own licenses](THIRD-PARTY-NOTICES.md). This independent fan project does not include the game or its assets.
