# Build from source

## Prerequisites

- Windows 10 or 11, Windows PowerShell 5.1 or PowerShell 7, and Python 3.10 or newer for the test and installer scripts.
- [LLVM-MinGW UCRT](https://github.com/mstorsjo/llvm-mingw/releases), including
  the i686 and x86_64 Windows compilers. The release toolchain was
  `llvm-mingw-20261006-ucrt-x86_64`.
- The headers from the [Meta PC SDK 1.10](https://developers.meta.com/vr/downloads/package/oculus-sdk-for-windows/1.10.0/).
  The two VR hosts share a compositor that uses these declarations. Supply the
  SDK root or `LibOVR/Include`. The package loads your installed runtime and
  ships without the SDK.
- Internet access for the first DXVK preparation. The build verifies the
  upstream archive and the x86 DLL and license hashes. For offline builds,
  stage the two exact x86 DLLs and license first with
  `tools-renderer/prepare-dxvk.ps1 -SourceDirectory <directory>`.
- [Inno Setup](https://jrsoftware.org/isinfo.php) for an installer.
- FFmpeg for the optional recording tests and in-game recorder. The recorder
  setup and controls are in [Installation](../INSTALLATION.md).

A full portable build and the standalone checks can run without a copy of the
game. Installed game files and a connected headset extend testing.

## Portable package

```powershell
.\build-vr.ps1 -ToolchainDirectory C:\tools\llvm-mingw -MetaSdkDirectory C:\tools\OculusSDK -SkipGameFixtures
```

You can also set `VR_TOOLCHAIN` and `H2_META_SDK`. Build output defaults to
`dist-vr-hitman2-main`. Use `-OutputDirectory` and `-CacheDirectory` for separate
builds. The script preserves a `vr.ini` already present in its output folder.
Use `-BuildOnly` to produce only the runtime package.

With the game and your PC VR runtime installed, start `Hitman2VR.exe` from the
package folder. Keep its DLLs, hosts, `vr.ini` and renderer folders together.
Use the launcher to select the game and runtime.

## Installer

```powershell
.\build-installer.ps1 -PackageDirectory .\dist-vr-hitman2-main -Toolchain C:\tools\llvm-mingw -Compiler "C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
```

Build from a Git checkout or from a Git export that includes the expanded
`SOURCE-REVISION`. The installer stages only listed runtime files, license
notices, and version-controlled settings. It starts with Automatic connection,
the Original renderer and cheats disabled. `-Plan` reports paths without
building. `-Fixture` uses a dedicated test AppId.

See the [test guide](../tests/README.md) and [third-party notices](../THIRD-PARTY-NOTICES.md).
