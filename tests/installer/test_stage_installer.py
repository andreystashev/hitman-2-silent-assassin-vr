import configparser
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('h2_installer_stage', Path(__file__).resolve().parents[2] / "installer/stage-installer.py")
stage = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stage)

DEFAULTS = '''[Connection]
Mode=Auto
RuntimeJson=
[Launcher]
GameExe=
Renderer=Original
[Renderer]
Mode=D3D8
[Game]
Cheats=0
MissionSelect=0
[VR]
AutoStart=1
[UI]
WristMenu=1
[Weapons]
PhysicalReload=1
Crosshair=0
'''

class Staging(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.base = Path(self.temp.name)
        self.root, self.package = self.base / 'root', self.base / 'package'
        self.output = self.base / 'output'
        self.root.mkdir(); self.package.mkdir()
        (self.root / 'installer/docs').mkdir(parents=True)
        for name in stage.DOCS:
            (self.root / 'installer/docs' / name).write_text('Public documentation', encoding='utf-8')
        (self.root / 'vr.ini').write_text(DEFAULTS, encoding='utf-16')
        (self.root / 'installer/cleanup-previous-install.ps1').write_text('isolated helper', encoding='utf-8')
        (self.root / 'SOURCE-REVISION').write_text('a' * 40, encoding='ascii')
        for name in stage.NOTICES:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('License fixture', encoding='utf-8')
        for name in stage.RUNTIME:
            path = self.package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'MZ runtime fixture 0.14.0-hitman2-vr')
        self.guard = self.base / 'guard.exe'; self.guard.write_bytes(b'MZ private fixture')
    def tearDown(self):
        self.temp.cleanup()

    def run_stage(self, version='0.14.0'):
        return stage.stage(self.root, self.package, self.guard, self.output, version)

    def test_allowlist_and_utf16_release_settings(self):
        (self.package / 'private-recording.mp4').write_bytes(b'private')
        (self.package / 'Hitman2VR.log').write_bytes(b'private paths and logs')
        (self.package / 'vr.ini').write_text('[Launcher]\nGameExe=personal choice', encoding='utf-16')
        self.run_stage()
        self.assertFalse((self.output / 'private-recording.mp4').exists())
        self.assertFalse((self.output / 'Hitman2VR.log').exists())
        defaults, installed = configparser.ConfigParser(), configparser.ConfigParser()
        defaults.read_string(DEFAULTS)
        installed.read(self.output / 'vr.ini', encoding='utf-16')
        self.assertEqual(dict(defaults.items()), dict(installed.items()))
        manifest = json.loads((self.output / 'payload-manifest.json').read_text())
        self.assertEqual(manifest['product'], 'Hitman 2 VR')
        self.assertEqual(manifest['sourceCommit'], 'a' * 40)
        for name in stage.NOTICES:
            self.assertEqual((self.output / name).read_bytes(), (self.root / name).read_bytes())
        for record in manifest['files']:
            self.assertEqual(record['sha256'], stage.digest((self.output / record['file']).read_bytes()))

    def test_on12_runtime_is_complete_and_benchmark_is_excluded(self):
        (self.package / 'measurement-host.exe').write_bytes(b'private benchmark')
        self.run_stage()
        for name in ('Play-Hitman2-On12-VR.cmd', 'Restore-Hitman2-On12.cmd',
                     'renderer-on12/d3d8.dll', 'renderer-on12/CheckOn12.exe',
                     'renderer-on12/LICENSE-d3d8to9.md',
                     'tools-renderer/h2-on12-renderer.ps1', 'tools-renderer/h2-on12-launch.ps1'):
            self.assertEqual((self.output / name).read_bytes(), (self.package / name).read_bytes())
        self.assertFalse((self.output / 'measurement-host.exe').exists())

    def test_utf8_source_defaults(self):
        (self.root / 'vr.ini').write_text(DEFAULTS, encoding='utf-8')
        self.run_stage()
        self.assertTrue((self.output / 'vr.ini').read_bytes().startswith(b'\xff\xfe'))

    def test_installer_profile_from_development_defaults(self):
        development = (DEFAULTS.replace('Mode=Auto', 'Mode=VDXR')
                       .replace('Renderer=Original', 'Renderer=DXVK')
                       .replace('Cheats=0', 'Cheats=1'))
        ini = self.root / 'vr.ini'
        ini.write_text(development, encoding='utf-16')
        self.run_stage()
        installed = configparser.ConfigParser()
        installed.read(self.output / 'vr.ini', encoding='utf-16')
        self.assertEqual(installed['Connection']['Mode'], 'Auto')
        self.assertEqual(installed['Launcher']['Renderer'], 'Original')
        self.assertEqual(installed['Game']['Cheats'], '0')
        self.assertEqual(installed['Weapons']['PhysicalReload'], '1')
        self.assertEqual(ini.read_text(encoding='utf-16'), development)

    def test_public_label_and_numeric_version_are_distinct(self):
        (self.package / 'Hitman2VR.dll').write_bytes(b'MZ 0.1.0.1-hitman2-vr')
        (self.package / 'Hitman2VR.exe').write_bytes(b'MZ' + 'Hitman 2 VR Alpha 1'.encode('utf-16-le'))
        stage.stage(self.root, self.package, self.guard, self.output, '0.1.0.1', 'Alpha 1', 'Alpha1')
        manifest = json.loads((self.output / 'payload-manifest.json').read_text())
        self.assertEqual(manifest['version'], '0.1.0.1')
        self.assertEqual(manifest['releaseLabel'], 'Alpha 1')
        self.assertEqual(manifest['releaseSlug'], 'Alpha1')

    def test_label_and_slug_are_validated_before_output(self):
        for label, slug in [('Alpha 1\nInjected', 'Alpha1'), ('Alpha 1', '../Alpha1'), ('Alpha "1"', 'Alpha1')]:
            with self.subTest(label=label, slug=slug):
                with self.assertRaises(ValueError):
                    stage.stage(self.root, self.package, self.guard, self.output, '0.14.0', label, slug)
                self.assertFalse(self.output.exists())

    def test_old_launcher_display_label_is_rejected(self):
        with self.assertRaises(ValueError):
            stage.stage(self.root, self.package, self.guard, self.output, '0.14.0', 'Alpha 1', 'Alpha1')
        self.assertFalse(self.output.exists())

    def test_personal_path_rejected_before_output(self):
        (self.package / 'LaunchVR.exe').write_bytes(b'path C:\\Users\\Fixture\\private')
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

    def test_wide_personal_path_rejected(self):
        (self.package / 'LaunchVR.exe').write_bytes('D:\\HitmanFixture\\personal'.encode('utf-16-le'))
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

    def test_missing_runtime_and_wrong_version_rejected(self):
        (self.package / 'Hitman2VRHost.exe').unlink()
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

    def test_stale_binary_version_rejected(self):
        (self.package / 'Hitman2VR.dll').write_bytes(b'MZ old 0.13.13-hitman2-vr')
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

    def test_altered_runtime_manifest_rejected(self):
        manifest = {'version':'0.14.0','repository':'hitman2-vr','files':{}}
        (self.package / 'BUILD-INFO.json').write_text(json.dumps(manifest))
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

    def test_personal_game_path_or_wrong_defaults_rejected(self):
        for old, new in [('GameExe=', 'GameExe=C:\\Personal\\hitman2.exe'), ('Crosshair=0','Crosshair=1'),('WristMenu=1','WristMenu=0'),('AutoStart=1','AutoStart=0')]:
            with self.subTest(setting=old):
                (self.root / 'vr.ini').write_text(DEFAULTS.replace(old,new), encoding='utf-16')
                with self.assertRaises(ValueError): self.run_stage()
                self.assertFalse(self.output.exists())

    def test_existing_output_and_nested_output_rejected(self):
        self.output.mkdir(); (self.output / 'canary').write_text('keep')
        with self.assertRaises(ValueError): self.run_stage()
        self.assertEqual((self.output / 'canary').read_text(), 'keep')
        self.output = self.package / 'nested output'
        with self.assertRaises(ValueError): self.run_stage()
        self.assertFalse(self.output.exists())

if __name__ == '__main__':
    unittest.main()
