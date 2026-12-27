"""Stage only public preview documentation and a verified installer.

No network, Git initialization, history copying, commit, or publication occurs.
Private build reports are read for verification and are never copied.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import tempfile


PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TEMPLATES = PROJECT_ROOT
LICENSES = (
    "MinHook-LICENSE.txt", "Oculus-SDK-LICENSE.txt", "DXVK-LICENSE.txt",
    "OpenXR-LICENSE.txt", "JsonCpp-LICENSE.txt", "OpenVR-LICENSE.txt",
    "LLVM-LICENSE.txt", "libcxx-LICENSE.txt", "libcxxabi-LICENSE.txt",
    "libunwind-LICENSE.txt", "compiler-rt-LICENSE.txt",
    "MinGW-w64-runtime-LICENSE.txt", "winpthreads-LICENSE.txt",
    "THIRD-PARTY-AUDIO.txt", "d3d8to9-LICENSE.txt", "Vulkan-Headers-LICENSE.txt",
)
DOCUMENTS = (
    "README.md", "CONTROLS.md", "INSTALLATION.md", "TROUBLESHOOTING.md",
    "KNOWN-ISSUES.md", "THIRD-PARTY-NOTICES.md", "RELEASE-NOTES.md",
    ".github/ISSUE_TEMPLATE/bug_report.md",
) + tuple("licenses/" + name for name in LICENSES)
REQUIRED_RUNTIME_FILES = (
    "Hitman2VR.dll", "Hitman2VR.exe", "Hitman2VRHost.exe",
    "Hitman2OpenXRHost.exe", "LaunchVR.exe", "H2GLConfig.exe",
    "openxr_loader.dll", "OPENXR-LICENSE", "JSONCPP-LICENSE", "vr.ini",
    "Hitman2VRSetupGuard.exe", "Hitman2VRSetupCleanup.ps1",
    "renderer/dxvk-x86/d3d8.dll", "renderer/dxvk-x86/d3d9.dll",
    "renderer/dxvk-x86/LICENSE", "renderer/dxvk-x86/provenance.json",
)
ON12_RUNTIME_FILES = (
    "Play-Hitman2-On12-VR.cmd", "Restore-Hitman2-On12.cmd",
    "renderer-on12/d3d8.dll", "renderer-on12/CheckOn12.exe",
    "renderer-on12/LICENSE-d3d8to9.md", "renderer-on12/upstream.json",
    "renderer-on12/provenance.json", "tools-renderer/h2-on12-launch.ps1",
    "tools-renderer/h2-on12-renderer.ps1",
)
ALLOWED_PAYLOAD = frozenset(REQUIRED_RUNTIME_FILES + ON12_RUNTIME_FILES + (
    "Launch-Hitman2-VR.cmd", "Play-Hitman2-DXVK-VR.cmd",
    "Play-Hitman2-OpenGL-VR.cmd", "Play-Hitman2-Original-VR.cmd", "Play-Hitman2-Original-WGC-VR.cmd",
    "Record-Hitman2-VR.cmd", "Record-VR.ps1", "Check-VR.ps1",
    "Show-Hitman2VR-Performance.cmd", "THIRD-PARTY-AUDIO.txt",
    "tools-renderer/h2-dxvk-launch.ps1", "tools-renderer/h2-dxvk-switch.ps1",
    "tools-renderer/h2-dxvk-switch.psm1", "tools-renderer/h2-opengl-launch.ps1",
    "tools-renderer/h2-game-install.psm1",
    "tools-renderer/Summarize-Hitman2VR-Performance.ps1",
    "scripts/record-vr.py", "README.md", "INSTALLATION.md", "CONTROLS.md",
    "TROUBLESHOOTING.md", "LICENSE", "THIRD-PARTY-NOTICES.md",
) + tuple("licenses/" + name for name in LICENSES))
HEX64 = re.compile(r"[0-9a-f]{64}")
PERSONAL = re.compile(r"(?i)[a-z]:[\\/]+(?:Users[\\/]+[^\\/\r\n\x00]+|SteamLibrary[\\/]|Hitman[^\\/\r\n\x00]*)")
PRIVATE_REPOSITORY = re.compile(r"https://github\.com/andreystashev/hitman-2-silent-assassin-vr-private(?:\.git|[/\s)]|$)")


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def checked_file(root: Path, name: str) -> Path:
    if not isinstance(name, str) or not name or any(c in name for c in "\\:\x00"):
        raise ValueError("Unsafe public input name")
    relative = PurePosixPath(name)
    if (relative.is_absolute() or any(part in ("", ".", "..") for part in name.split("/"))
            or relative.as_posix() != name):
        raise ValueError("Unsafe public input path")
    result = root.joinpath(*relative.parts)
    for ancestor in (result, *result.parents):
        if ancestor == root.parent:
            break
        if ancestor.is_symlink():
            raise ValueError("Linked public input refused: " + name)
    if not result.is_file() or not result.resolve().is_relative_to(root.resolve()):
        raise ValueError("Missing regular public input: " + name)
    return result


def private_path(data: bytes) -> bool:
    # ASCII and UTF-16 PE strings/INI text must both be inspected.
    return bool(PERSONAL.search(data.decode("utf-8", errors="ignore"))
                or PERSONAL.search(data.decode("utf-16-le", errors="ignore")))


def stage(installer: Path, payload: Path, output: Path, templates: Path,
          report: Path | None = None, *, version: str = "0.1.0.1",
          label: str = "Alpha 1", slug: str = "Alpha1", tag: str = "alpha-1") -> dict:
    installer, payload, output, templates = map(lambda p: Path(p).absolute(),
                                              (installer, payload, output, templates))
    previews = {("0.1.0.1", "Alpha 1", "Alpha1", "alpha-1"),
                ("0.1.0.2", "Alpha 2 RC1", "Alpha2-RC1", "alpha-2-rc1"),
                ("0.1.0.3", "Alpha 3", "Alpha3", "alpha-3"),
                ("0.1.0.4", "Alpha 4", "Alpha4", "alpha-4")}
    if (version, label, slug, tag) not in previews:
        raise ValueError("Unsupported explicit public preview version/label/tag")
    if output.exists() or output.is_symlink():
        raise ValueError("Choose a new public output; existing files are never replaced")
    if any(output.resolve().is_relative_to(root.resolve()) for root in (payload, templates, installer.parent)):
        raise ValueError("Public output must be separate from its inputs")

    manifest_bytes = checked_file(payload, "payload-manifest.json").read_bytes()
    manifest = json.loads(manifest_bytes.decode("utf-8-sig"))
    if (manifest.get("schemaVersion") != 1 or manifest.get("product") != "Hitman 2 VR"
            or manifest.get("version") != version or manifest.get("releaseLabel") != label
            or manifest.get("releaseSlug") != slug):
        raise ValueError("Installer payload is not the requested release version")
    entries = manifest.get("files")
    if not isinstance(entries, list) or not entries or len(entries) > 256:
        raise ValueError("Invalid payload file list")
    seen = set()
    for entry in entries:
        name, expected = entry.get("file"), entry.get("sha256")
        if not isinstance(name, str) or name.casefold() in seen or name not in ALLOWED_PAYLOAD:
            raise ValueError("Invalid, duplicate or unapproved payload file")
        seen.add(name.casefold())
        data = checked_file(payload, name).read_bytes()
        if (not isinstance(expected, str) or not HEX64.fullmatch(expected)
                or digest(data) != expected or private_path(data)):
            raise ValueError("Payload hash/privacy check failed: " + name)
    if any(name.casefold() not in seen for name in (REQUIRED_RUNTIME_FILES + (ON12_RUNTIME_FILES if tag != "alpha-1" else ()))):
        raise ValueError("Payload lacks a required runtime or notice")
    if tag in ("alpha-3", "alpha-4") and "play-hitman2-original-wgc-vr.cmd" not in seen:
        raise ValueError("Missing WGC launch helper")
    actual_payload = {p.relative_to(payload).as_posix() for p in payload.rglob("*") if p.is_file()}
    if actual_payload != {entry["file"] for entry in entries} | {"payload-manifest.json"}:
        raise ValueError("Unlisted payload contents could have entered the installer")

    expected_name = "Hitman2VR-" + slug + "-Setup.exe"
    if installer.name != expected_name or installer.is_symlink() or not installer.is_file():
        raise ValueError("Installer filename does not match release")
    installer_bytes = installer.read_bytes()
    if not installer_bytes.startswith(b"MZ") or private_path(installer_bytes):
        raise ValueError("Installer is not a clean Windows executable")
    installer_sha = digest(installer_bytes)
    report_path = Path(report) if report else installer.parent / "installer-build.json"
    build = json.loads(report_path.read_text(encoding="utf-8-sig"))
    if (build.get("fixture") is not False or build.get("version") != version
            or build.get("releaseLabel") != label or build.get("releaseSlug") != slug
            or build.get("sourceCommit") != manifest.get("sourceCommit")
            or build.get("installer") != expected_name or build.get("installerSha256") != installer_sha
            or build.get("payloadManifestSha256") != digest(manifest_bytes)):
        raise ValueError("Installer build report differs or is a test fixture")

    repository = {}
    for name in DOCUMENTS:
        base = PROJECT_ROOT if templates == DEFAULT_TEMPLATES and name.startswith("licenses/") else templates
        data = checked_file(base, name).read_bytes()
        if not data or private_path(data):
            raise ValueError("Empty or private public documentation: " + name)
        if name.endswith(".md"):
            text = data.decode("utf-8-sig")
            if PRIVATE_REPOSITORY.search(text) or "0.14.0" in text:
                raise ValueError("Private development reference or stale public branding: " + name)
        repository[name] = data
    readme = repository["README.md"].decode("utf-8-sig")
    notes = repository["RELEASE-NOTES.md"].decode("utf-8-sig")
    if label not in readme or tag not in readme or expected_name not in readme or label not in notes:
        raise ValueError("Public README/release notes lack the requested release branding")
    repository[".gitignore"] = (
        b"*.exe\n*.dll\n*.zip\n*.ini\n*.log\n*.dmp\n*.bmp\n*.tmp\n"
        b"recordings/\n.cache-build/\n__pycache__/\ninstaller-build.json\nBUILD-INFO.json\n"
    )
    assets = {
        expected_name: installer_bytes,
        expected_name + ".sha256": (installer_sha + "  " + expected_name + "\n").encode("ascii"),
        "RELEASE-NOTES.md": repository["RELEASE-NOTES.md"],
    }
    # Hashes identify the exact release. Private source revision/history and
    # detailed build paths are deliberately not part of the public record.
    record = {
        "formatVersion": 1, "product": "Hitman 2: Silent Assassin VR",
        "edition": label, "channel": "alpha", "releaseTag": tag, "prerelease": True,
        "installer": expected_name, "installerSha256": installer_sha,
        "payloadManifestSha256": digest(manifest_bytes),
        "files": [{"file": name, "sha256": digest(data), "size": len(data)}
                  for name, data in sorted(assets.items())],
    }
    assets["release.json"] = (json.dumps(record, indent=2) + "\n").encode("utf-8")
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(prefix=".hitman2-public-", dir=output.parent)).absolute()
    try:
        for folder, files in (("repository", repository), ("assets", assets)):
            for name, data in files.items():
                path = temporary / folder / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
        temporary.rename(output)
    except BaseException:
        if temporary.is_dir() and temporary.resolve().is_relative_to(output.parent.resolve()):
            shutil.rmtree(temporary)
        raise
    return record


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("installer", "payload", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--templates", type=Path,
                        default=DEFAULT_TEMPLATES)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--version", default="0.1.0.3")
    parser.add_argument("--label", default="Alpha 3")
    parser.add_argument("--slug", default="Alpha3")
    parser.add_argument("--tag", default="alpha-3")
    args = parser.parse_args()
    record = stage(args.installer, args.payload, args.output, args.templates, args.report,
                   version=args.version, label=args.label, slug=args.slug, tag=args.tag)
    print("Local public repository: " + str(args.output / "repository"))
    print("Local release assets: " + str(args.output / "assets"))
    print("Installer SHA256: " + record["installerSha256"])
    print("No GitHub repository, commit, release or upload was created.")


if __name__ == "__main__":
    main()
