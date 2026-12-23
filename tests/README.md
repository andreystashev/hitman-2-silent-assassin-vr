# Tests

- `unit/` contains small checks for settings, input, camera and gameplay policy, and frame layout.
- `integration/` contains fixtures for native callsites, renderer behavior, host/recorder IPC, and release staging.
- `tools/` contains test runners and tests for the renderer and setup tools.
- `installer/` contains the isolated installer and relocation checks.

Use a [portable package](../docs/BUILD.md) as test input.

```powershell
.\tests\run.ps1 -PackageDirectory .\dist-vr-hitman2-main -SkipGameFixtures
```

Pass `-ToolchainDirectory` and `-MetaSdkDirectory` or use the build environment
variables. Omit `-SkipGameFixtures` to discover supported installations, and
pass `-GameExecutable` to select a specific Steam or GOG executable. The
original-game fixtures load renderer copies or read the installed binaries.
They write setup and recovery test data into isolated copies. `-CheckOn12` and
`-CheckDxvkGpu` enable extra GPU transport checks. `-CheckHeadset` on
`build-vr.ps1` requires a connected headset.

For quick settings and launch checks, run:

```powershell
python tests/tools/test_foundation.py --toolchain C:\tools\llvm-mingw
python -m unittest discover -s tests/tools -p test_foundation_runner.py
```

The first command accepts `--module settings`, `--module runtime`,
`--arch x64`, `--list`, or `--build-only`. `Hitman2VR.exe --ui-smoke` drives the
settings window without saving or starting the game. `LaunchVR.exe --self-test`
tests launch plumbing locally. Installer workflow tests require a build report
from `build-installer.ps1 -Fixture`.
