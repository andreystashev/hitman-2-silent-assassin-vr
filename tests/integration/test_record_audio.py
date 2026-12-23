"""Recorder uses only the current game's fresh, verified audio routing status."""
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import sys
import time
import unittest

spec = importlib.util.spec_from_file_location('h2_record_audio', Path(__file__).resolve().parents[2] / "scripts/record-vr.py")
r = importlib.util.module_from_spec(spec)
spec.loader.exec_module(r)


class RecorderAudio(unittest.TestCase):
    def status(self, folder, **changes):
        state = dict(gamePid=42, phase='running', verified=True,
                     device='Headphones (Oculus Virtual Audio Device)')
        state.update(changes)
        path = Path(folder, 'Hitman2VR-audio-status.json')
        path.write_text(json.dumps(state), encoding='utf-8')
        return path

    def test_explicit_device_wins_without_reading_status(self):
        self.assertEqual(r.launcher_audio_device(42, 'chosen-output', '.', None, 0), 'chosen-output')

    def test_current_verified_game_device(self):
        with tempfile.TemporaryDirectory() as folder:
            self.status(folder)
            self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0),
                             'Headphones (Oculus Virtual Audio Device)')

    def test_other_game_stopped_unverified_and_invalid_device_are_ignored(self):
        with tempfile.TemporaryDirectory() as folder:
            for changes in (dict(gamePid=99), dict(phase='stopped'), dict(verified=False),
                            dict(verified='true'), dict(device=''), dict(device=[])):
                self.status(folder, **changes)
                self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0), '')

    def test_stale_or_future_route_does_not_select_a_device(self):
        with tempfile.TemporaryDirectory() as folder:
            for delta in (-6, 10):
                path = self.status(folder)
                tick = time.time() + delta
                os.utime(path, (tick, tick))
                self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0), '')

    def test_new_status_tolerates_small_filesystem_clock_jitter(self):
        with tempfile.TemporaryDirectory() as folder:
            path = self.status(folder)
            tick = time.time() + .02
            os.utime(path, (tick, tick))
            self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0),
                             'Headphones (Oculus Virtual Audio Device)')

    def test_root_recorder_finds_current_package(self):
        with tempfile.TemporaryDirectory() as folder:
            package = Path(folder, 'dist-vr-hitman2-test')
            package.mkdir()
            self.status(package, device='VR headphones')
            self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0), 'VR headphones')

    def test_native_device_name_preserves_unicode(self):
        with tempfile.TemporaryDirectory() as folder:
            self.status(folder, device='\u041d\u0430\u0443\u0448\u043d\u0438\u043a\u0438 (Oculus Virtual Audio Device)')
            self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0),
                             '\u041d\u0430\u0443\u0448\u043d\u0438\u043a\u0438 (Oculus Virtual Audio Device)')

    def test_invalid_status_keeps_system_default(self):
        with tempfile.TemporaryDirectory() as folder:
            for text in ('{', '[]', 'null'):
                Path(folder, 'Hitman2VR-audio-status.json').write_text(text, encoding='utf-8')
                self.assertEqual(r.launcher_audio_device(42, '', folder, None, 0), '')


if __name__ == '__main__':
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
