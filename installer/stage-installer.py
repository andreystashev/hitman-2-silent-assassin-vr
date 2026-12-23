"""Stage a portable, allowlisted Hitman 2 VR setup payload without game changes."""
import argparse
import configparser
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess

RUNTIME = (
    'Hitman2VR.exe', 'Hitman2VR.dll', 'Hitman2VRHost.exe', 'Hitman2OpenXRHost.exe',
    'LaunchVR.exe', 'H2GLConfig.exe', 'openxr_loader.dll', 'OPENXR-LICENSE', 'JSONCPP-LICENSE',
    'Launch-Hitman2-VR.cmd', 'Play-Hitman2-DXVK-VR.cmd', 'Play-Hitman2-OpenGL-VR.cmd',
    'Play-Hitman2-Original-VR.cmd', 'Play-Hitman2-Original-WGC-VR.cmd', 'Record-Hitman2-VR.cmd', 'Record-VR.ps1', 'Check-VR.ps1',
    'Show-Hitman2VR-Performance.cmd', 'THIRD-PARTY-AUDIO.txt',
    'renderer/dxvk-x86/d3d8.dll', 'renderer/dxvk-x86/d3d9.dll',
    'renderer/dxvk-x86/LICENSE', 'renderer/dxvk-x86/provenance.json',
    'tools-renderer/h2-dxvk-launch.ps1', 'tools-renderer/h2-dxvk-switch.ps1',
    'tools-renderer/h2-dxvk-switch.psm1', 'tools-renderer/h2-opengl-launch.ps1',
    'tools-renderer/h2-game-install.psm1', 'tools-renderer/Summarize-Hitman2VR-Performance.ps1',
    'scripts/record-vr.py',
    'Play-Hitman2-On12-VR.cmd', 'Restore-Hitman2-On12.cmd',
    'renderer-on12/d3d8.dll', 'renderer-on12/CheckOn12.exe',
    'renderer-on12/LICENSE-d3d8to9.md', 'renderer-on12/upstream.json',
    'renderer-on12/provenance.json', 'tools-renderer/h2-on12-launch.ps1',
    'tools-renderer/h2-on12-renderer.ps1',
)
DOCS = ('README.md', 'INSTALLATION.md', 'CONTROLS.md', 'TROUBLESHOOTING.md')
NOTICES = ('LICENSE', 'THIRD-PARTY-NOTICES.md') + tuple(
    'licenses/' + name for name in (
        'MinHook-LICENSE.txt', 'Oculus-SDK-LICENSE.txt', 'DXVK-LICENSE.txt',
        'OpenXR-LICENSE.txt', 'JsonCpp-LICENSE.txt', 'LLVM-LICENSE.txt',
        'libcxx-LICENSE.txt', 'libcxxabi-LICENSE.txt', 'libunwind-LICENSE.txt',
        'compiler-rt-LICENSE.txt', 'MinGW-w64-runtime-LICENSE.txt', 'winpthreads-LICENSE.txt',
        'THIRD-PARTY-AUDIO.txt', 'd3d8to9-LICENSE.txt', 'Vulkan-Headers-LICENSE.txt',
    )
)
PERSONAL = re.compile(rb'(?i)[A-Z]:[\\/]+(?:Users[\\/]+[^\\/\x00\r\n]+|SteamLibrary[\\/]|Hitman[^\\/\x00\r\n]*)')

def digest(data):
    return hashlib.sha256(data).hexdigest()

def read(path, boundary):
    if not path.is_file() or path.is_symlink() or not path.resolve().is_relative_to(boundary.resolve()):
        raise ValueError('Missing input or linked input outside its directory: ' + str(path.name))
    data = path.read_bytes()
    if not data:
        raise ValueError('Empty required input: ' + path.name)
    return data

def source_revision(root):
    if (root / '.git').exists():
        commit = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
    else:
        commit = read(root / 'SOURCE-REVISION', root).decode('ascii').strip()
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ValueError('Use a Git checkout or an export with an expanded SOURCE-REVISION')
    return commit

def installation_settings(ini):
    text = ini.decode('utf-16' if ini.startswith((b'\xff\xfe', b'\xfe\xff')) else 'utf-8-sig')
    config = configparser.ConfigParser(interpolation=None)
    config.optionxform = str
    config.read_string(text)
    release_defaults = {
        'Connection': {'Mode': 'Auto'},
        'Launcher': {'Renderer': 'Original'},
        'Renderer': {'Mode': 'D3D8'},
        'Game': {'Cheats': '0', 'MissionSelect': '0'},
    }
    for section, options in release_defaults.items():
        if not config.has_section(section):
            config.add_section(section)
        for key, value in options.items():
            config.set(section, key, value)
    expected = {
        ('Launcher', 'GameExe'): '',
        ('Connection', 'RuntimeJson'): '',
        ('VR', 'AutoStart'): '1',
        ('UI', 'WristMenu'): '1',
        ('Weapons', 'PhysicalReload'): '1',
        ('Weapons', 'Crosshair'): '0',
    }
    for (section, key), value in expected.items():
        if not config.has_option(section, key) or config.get(section, key).strip() != value:
            raise ValueError('Unexpected release default: ' + section + '/' + key)
    output = io.StringIO()
    config.write(output, space_around_delimiters=False)
    return b'\xff\xfe' + output.getvalue().replace('\n', '\r\n').encode('utf-16-le')

def stage(root, package, guard, output, version, release_label=None, release_slug=None):
    root, package, guard, output = map(lambda p: Path(p).absolute(), (root, package, guard, output))
    if not re.fullmatch(r'\d+(?:\.\d+){2,3}', version) or any(int(x) > 65535 for x in version.split('.')):
        raise ValueError('Version requires three or four numeric components from 0 to 65535')
    branded = release_label is not None and release_label != version
    release_label = release_label or version
    release_slug = release_slug or version
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9 ._-]{0,63}', release_label):
        raise ValueError('Release label must be a short plain-text release name')
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,63}', release_slug):
        raise ValueError('Release slug must be filename-safe')
    if output.exists() or output.is_symlink():
        raise ValueError('Installer staging must use a new directory')
    if output.resolve().is_relative_to(package.resolve()) or package.resolve().is_relative_to(output.resolve()):
        raise ValueError('Installer output and runtime input must be separate')
    commit = source_revision(root)
    source = None
    if (package / 'BUILD-INFO.json').exists():
        source = json.loads(read(package / 'BUILD-INFO.json', package).decode('utf-8-sig'))
        if source.get('version') != version or source.get('repository') != 'hitman2-vr':
            raise ValueError('Runtime package manifest has a different version or product')
    files = {}
    for name in RUNTIME:
        data = read(package / name, package)
        if source and source.get('files', {}).get(name) != digest(data):
            raise ValueError('Runtime package hash differs: ' + name)
        files[name] = data
    # Start from the tracked settings and apply the installer connection and
    # renderer profile. The portable package may carry a development profile.
    files['vr.ini'] = installation_settings(read(root / 'vr.ini', root))
    files['Hitman2VRSetupGuard.exe'] = read(guard, guard.parent)
    files['Hitman2VRSetupCleanup.ps1'] = read(root / 'installer/cleanup-previous-install.ps1', root)
    for name in DOCS:
        files[name] = read(root / 'installer/docs' / name, root)
    for name in NOTICES:
        files[name] = read(root / name, root)
    for name, data in files.items():
        if PERSONAL.search(data) or PERSONAL.search(data.decode('utf-16-le', errors='ignore').encode('utf-8')):
            raise ValueError('Personal machine path in installer payload: ' + name)
    if (version + '-hitman2-vr').encode() not in files['Hitman2VR.dll']:
        raise ValueError('Runtime DLL version does not match installer')
    if branded and release_label.encode('utf-16-le') not in files['Hitman2VR.exe']:
        raise ValueError('Runtime launcher display name does not match installer release label')
    output.mkdir(parents=True)
    records = []
    for name, data in sorted(files.items()):
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        records.append({'file': name, 'sha256': digest(data)})
    manifest = {'schemaVersion': 1, 'product': 'Hitman 2 VR', 'version': version,
                'releaseLabel': release_label, 'releaseSlug': release_slug,
                'sourceCommit': commit, 'files': records}
    (output / 'payload-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print(f'Staged {len(records)} portable installer payload files for {version}')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('root', 'package', 'guard', 'output', 'version'):
        parser.add_argument('--' + key, required=True)
    parser.add_argument('--release-label')
    parser.add_argument('--release-slug')
    stage(**vars(parser.parse_args()))
