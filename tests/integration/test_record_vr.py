"""Recorder geometry, playable A/V completion and the production Hitman2 IPC."""
import ctypes as C
import importlib.util
import os
from pathlib import Path
import struct
import sys
import unittest
from unittest import mock
import shutil
import subprocess
import tempfile
import threading
import time
import wave

ROOT = Path(__file__).resolve().parents[2]

spec = importlib.util.spec_from_file_location('record_vr', Path(__file__).resolve().parents[2] / "scripts/record-vr.py")
r = importlib.util.module_from_spec(spec)
spec.loader.exec_module(r)


class PrivateGameBuffer:
    """Reserve the v8 address range; commit only pixels used by this test."""
    def __init__(self):
        self.kernel = C.WinDLL('kernel32', use_last_error=True)
        self.kernel.VirtualAlloc.argtypes = [C.c_void_p, C.c_size_t, C.c_uint32, C.c_uint32]
        self.kernel.VirtualAlloc.restype = C.c_void_p
        self.kernel.VirtualFree.argtypes = [C.c_void_p, C.c_size_t, C.c_uint32]
        self.address = self.kernel.VirtualAlloc(None, r.MAP_SIZE, 0x2000, 4)
        if not self.address:
            raise C.WinError(C.get_last_error())
        self.commit(0, r.HEADER_SIZE)
        for eye in range(2):
            self.commit(r.HEADER_SIZE + eye*r.EYE_SIZE, 96)

    def commit(self, offset, count):
        if not self.kernel.VirtualAlloc(self.address + offset, count, 0x1000, 4):
            raise C.WinError(C.get_last_error())

    def pixels(self, eye, count):
        self.commit(r.HEADER_SIZE + eye*r.EYE_SIZE + 96, count)

    def close(self):
        if self.address:
            self.kernel.VirtualFree(self.address, 0, 0x8000)
            self.address = None


def circle_frame(kind=1):
    width, height = 800, 400
    pixels = bytearray(bytes((0, 0, 0, 255)) * width * height)
    # A circle in projection space is an ellipse in the raw non-square texture.
    for y in range(150, 251):
        dx = int(100 * max(0, 1 - ((y - 200) / 50) ** 2) ** .5)
        start = (y * width + 400 - dx) * 4
        pixels[start:start + (2 * dx + 1) * 4] = bytes((0, 0, 255, 255)) * (2 * dx + 1)
    return r.Frame(width, height, bytes(pixels), (1, 1, 1, 1), kind)


def red_bounds(pixels, width):
    points = [i for i in range(len(pixels) // 4) if pixels[4*i+2] > 200 and pixels[4*i] < 20]
    return max(i % width for i in points) - min(i % width for i in points) + 1, max(i // width for i in points) - min(i // width for i in points) + 1


class FFmpegDiscovery(unittest.TestCase):
    def test_relocated_program_folders_and_optional_streamer(self):
        with tempfile.TemporaryDirectory(prefix='Hitman2 encoder ') as directory:
            programs = Path(directory) / '\u041f\u0440\u043e\u0433\u0440\u0430\u043c\u043c\u044b'
            installed = programs / 'Virtual Desktop Streamer' / 'ffmpeg.exe'
            installed.parent.mkdir(parents=True)
            installed.write_bytes(b'not executed')
            with mock.patch.dict(r.os.environ, {'ProgramW6432': str(programs)}, clear=True), mock.patch.object(r.shutil, 'which', return_value='path-ffmpeg'):
                self.assertEqual(r.find_ffmpeg(), str(installed))
                self.assertEqual(r.find_ffmpeg(software=True), 'path-ffmpeg')

    def test_absent_installations_use_path_without_a_fixed_drive(self):
        with mock.patch.dict(r.os.environ, {}, clear=True), mock.patch.object(r.shutil, 'which', return_value='path-ffmpeg'), mock.patch.object(r.Path, 'is_file') as exists:
            self.assertEqual(r.find_ffmpeg(), 'path-ffmpeg')
            exists.assert_not_called()
        with mock.patch.dict(r.os.environ, {'ProgramFiles': 'relative-folder'}, clear=True), mock.patch.object(r.shutil, 'which', return_value=None), mock.patch.object(r.Path, 'is_file') as exists:
            self.assertIsNone(r.find_ffmpeg())
            exists.assert_not_called()


class RecordingControls(unittest.TestCase):
    def test_wait_stop_and_rearm(self):
        started, stopped, quit_now = threading.Event(), threading.Event(), threading.Event()
        captures = []
        def capture(stop):
            captures.append(1)
            started.set()
            while not stop():
                time.sleep(.001)
            stopped.set()
        actions = [[], [2], [1], [1], [2], [], [1], [2]]
        def events():
            if not actions:
                quit_now.set()
                return []
            if len(actions) == 6:
                self.assertFalse(captures, 'waiting and stop do not start a clip')
            if len(actions) in (5, 1):
                self.assertTrue(started.wait(1))
                started.clear()
            if len(actions) == 3:
                self.assertTrue(stopped.wait(1))
            return actions.pop(0)
        with mock.patch.object(r, 'RecordingHotkeys') as keys, mock.patch.object(r, 'console_stop', return_value=False):
            keys.return_value.__enter__.return_value.events.side_effect = events
            r.run_hotkeys(quit_now.is_set, capture)
        self.assertEqual(len(captures), 2)

    def test_audio_clock_recovers_from_a_silent_device_and_excess_packets(self):
        clock = r.AudioClock()
        wav = mock.Mock()
        clock.write(wav, bytes(480 * 4), .01)
        clock.write(wav, bytes(480 * 4), 1.02)
        self.assertEqual(clock.samples, 48960)
        clock.write(wav, bytes(4800 * 4), 1.03)
        self.assertEqual(clock.samples, 49440)
        self.assertEqual(sum(len(c.args[0]) for c in wav.writeframesraw.call_args_list), clock.samples * 4)


class RecordingView(unittest.TestCase):
    def test_gpu_only_scene_replaces_stale_menu_and_yields_to_next_panel(self):
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        buffer.pixels(0, 16)
        base = buffer.address + r.HEADER_SIZE
        storage = C.create_string_buffer(144)
        mirror = r.CompositorFrames.__new__(r.CompositorFrames)
        mirror.address = C.addressof(storage)
        mirror.kernel = mock.Mock()
        mirror.kernel.GetTickCount.return_value = 1020
        source = r.FrameSource(buffer.address, 0, mirror, None)
        def menu(seq, tick):
            C.c_uint32.from_address(base).value = seq
            C.memmove(base + 16, struct.pack('<4IQ', 2, 2, 8, tick, seq), 24)
            C.c_uint32.from_address(base + 92).value = 2
        def scene(seq, tick):
            C.memmove(mirror.address + 64, struct.pack('<8IQ', seq, 42, tick, 0, 1, 2, 2, 8, seq), 40)
        scene(2, 990)
        self.assertEqual(source.read().kind, 1, 'GPU startup needs no CPU frame')
        menu(2, 1000)
        self.assertEqual(source.read().kind, 2)
        self.assertIsNone(source.read())
        scene(4, 1010)
        self.assertEqual(source.read().kind, 1)
        self.assertIsNone(source.read(), 'stale panel cannot flash again')
        menu(4, 1020)
        self.assertEqual(source.read().kind, 2)
        self.assertIsNone(source.read())


    def test_game_mapping_header_rejects_old_abi_before_large_view(self):
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        pid = 1234

        class Kernel:
            def __init__(self):
                self.sizes = []
            def MapViewOfFile(self, handle, access, high, low, size):
                self.sizes.append(size)
                return buffer.address
            def UnmapViewOfFile(self, address):
                self.assert_address = address

        kernel = Kernel()
        C.memmove(buffer.address, struct.pack('<4I', r.MAGIC, 7, 25166272, pid), 16)
        with self.assertRaisesRegex(RuntimeError, 'same package'):
            r.open_game_view(kernel, 1, pid)
        self.assertEqual(kernel.sizes, [16])
        kernel.sizes.clear()
        C.memmove(buffer.address, struct.pack('<4I', r.MAGIC, r.VERSION, r.MAP_SIZE, pid), 16)
        self.assertEqual(r.open_game_view(kernel, 1, pid), buffer.address)
        self.assertEqual(kernel.sizes, [16, r.MAP_SIZE])
        kernel.sizes.clear()
        C.c_uint32.from_address(buffer.address).value = 0
        self.assertIsNone(r.open_game_view(kernel, 1, pid))
        self.assertEqual(kernel.sizes, [16])

    def test_corrects_projection_aspect_and_preserves_menus(self):
        renderer = r.NaturalView(output=(640, 360))
        try:
            w, h = red_bounds(renderer.transform(circle_frame()), 640)
            self.assertLess(abs(w/h - 1), .04, 'projection-space circle must remain circular')
            for kind in (0, 2, 3, 4):
                menu = renderer.transform(circle_frame(kind))
                w, h = red_bounds(menu, 640)
                self.assertLess(abs(w/h - 2), .06, 'native UI/scope retain their original image aspect')
                self.assertEqual(menu[:640*20*4], bytes(640*20*4), 'previous scene pixels cannot persist in menu bars')
        finally:
            renderer.close()
            renderer.close()

    def test_optical_axis_and_fov_limits(self):
        f = r.Frame(1800, 1000, b'', (1.3, .8, 1.1, .9), 1)
        (x, y, w, h), dst = r.video_rect(f, 90)
        self.assertLess(abs((x+w/2)/1800 - 1.3/2.1), .001)
        self.assertLess(abs((y+h/2)/1000 - 1.1/2), .001)
        self.assertLessEqual(x+w, 1800)
        self.assertLessEqual(y+h, 1000)
        self.assertGreaterEqual(x, 0)
        self.assertGreaterEqual(y, 0)
        narrow = r.video_rect(f, 70)[0]
        self.assertLess(narrow[2], w)
        self.assertLess(narrow[3], h)
        invalid = f._replace(fov=(float('nan'), 1, 1, 1))
        self.assertEqual(r.video_rect(invalid)[0], (0, 0, 1800, 1000))

    def test_snapshot_carries_same_frame_projection_metadata(self):
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        base = buffer.address + r.HEADER_SIZE
        C.c_uint32.from_address(base).value = 2
        C.memmove(base+16, struct.pack('<4I', 8, 4, 32, 1000), 16)
        C.memmove(base+32, struct.pack('<Q', 1), 8)
        C.memmove(base+76, struct.pack('<4fI', 1.25, .75, 1, 1, 1), 20)
        pixels = bytes((4, 5, 6, 255)) * 32
        buffer.pixels(0, len(pixels))
        C.memmove(base+96, pixels, len(pixels))
        frame = r.snapshot(buffer.address, 0)
        self.assertEqual(frame.fov, (1.25, .75, 1, 1))
        self.assertEqual(frame.kind, 1)
        self.assertEqual(frame.pixels, pixels)
        C.c_uint32.from_address(base).value = 3
        self.assertIsNone(r.snapshot(buffer.address, 0))

    def test_hitman2_full_height_and_right_eye_are_not_blood_money_layout(self):
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        base = buffer.address + r.HEADER_SIZE + r.EYE_SIZE
        C.c_uint32.from_address(base).value = 2
        C.memmove(base+16, struct.pack('<4I', 1600, 1200, 6400, 1000), 16)
        C.memmove(base+32, struct.pack('<Q', 9), 8)
        C.memmove(base+76, struct.pack('<4fI', 1.25, .75, 1, 1, 2), 20)
        pixels = bytes((40, 80, 120, 255)) * 1600 * 1200
        buffer.pixels(1, len(pixels))
        C.memmove(base+96, pixels, len(pixels))
        frame = r.snapshot(buffer.address, 1)
        self.assertEqual((frame.width, frame.height, frame.kind), (1600, 1200, 2))
        self.assertEqual(frame.pixels, pixels)
        self.assertIsNone(r.snapshot(buffer.address, 0), 'unpublished left eye cannot alias right')

    def test_snapshot_rejects_unpublished_or_unknown_native_frame(self):
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        base = buffer.address + r.HEADER_SIZE
        C.c_uint32.from_address(base).value = 2
        C.memmove(base+16, struct.pack('<4I', 8, 4, 32, 1000), 16)
        C.memmove(base+76, struct.pack('<4fI', 1, 1, 1, 1, 1), 20)
        self.assertIsNone(r.snapshot(buffer.address, 0), 'frameId zero is not published')
        C.memmove(base+32, struct.pack('<Q', 1), 8)
        C.c_uint32.from_address(base+92).value = 99
        self.assertIsNone(r.snapshot(buffer.address, 0), 'unknown native kind is not ordinary video')

    def test_h2_bounded_4_by_3_wide_and_tall_frames_and_mirror_limits(self):
        self.assertEqual((r.VERSION, r.MAP_SIZE, r.EYE_SIZE), (8, 536871360, 268435584))
        self.assertEqual(r.RECORDING_MAP_SIZE, 12583040)
        buffer = PrivateGameBuffer()
        self.addCleanup(buffer.close)
        base = buffer.address + r.HEADER_SIZE + r.EYE_SIZE
        for frame_id, (width, height) in enumerate(((3840, 2160), (5120, 1440), (2160, 3840), (2048, 1080), (1024, 1536)), 1):
            C.c_uint32.from_address(base).value = frame_id*2 - 1
            buffer.pixels(1, width*height*4)
            C.memmove(base+16, struct.pack('<4IQ', width, height, width*4, 1000, frame_id), 24)
            C.memmove(base+76, struct.pack('<4fI', 1, 1, 1, 1, 2), 20)
            C.memset(base+96, frame_id, width*height*4)
            self.assertIsNone(r.snapshot(buffer.address, 1))
            C.c_uint32.from_address(base).value = frame_id*2
            frame = r.snapshot(buffer.address, 1)
            self.assertEqual((frame.width, frame.height, len(frame.pixels)), (width, height, width*height*4))
            self.assertEqual(frame.pixels[0], frame_id)
            self.assertEqual(frame.pixels[-1], frame_id)
        C.c_uint32.from_address(base+16).value = r.MAX_WIDTH + 1
        self.assertIsNone(r.snapshot(buffer.address, 1))


def native_producer():
    """Compile the independent producer against the actual pointer-free C++ ABI."""
    if getattr(native_producer, 'built', None):
        return native_producer.built
    toolchain = os.environ.get('VR_TOOLCHAIN')
    if not toolchain:
        raise unittest.SkipTest('Set VR_TOOLCHAIN for the native ABI fixture')
    compiler = Path(toolchain) / 'bin/i686-w64-mingw32-clang++.exe'
    if not compiler.exists():
        raise unittest.SkipTest('The x86 C++ toolchain is needed for the real ABI fixture')
    output = ROOT / '.cache-build/recorder-tests/recorder-ipc-fixture.exe'
    output.parent.mkdir(parents=True, exist_ok=True)
    result = subprocess.run([str(compiler), '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
        '-static', '-municode', '-I', str(ROOT / 'src'), str(ROOT / 'tests/integration/h2_recorder_ipc_fixture.cpp'),
        '-o', str(output)], capture_output=True, text=True)
    if result.returncode:
        raise AssertionError('Native recorder fixture failed to compile:\n' + result.stdout + result.stderr)
    native_producer.built = output
    return output


def video_colors(pixels):
    def color(pixel):
        red, green, blue = pixel
        if green > red + 60 and blue > red + 60 and abs(green-blue) < 65:
            return 'composited_scene'
        if red > green + 60 and blue > green + 60 and abs(red-blue) < 40:
            return 'next_mission'
        if red > blue + 60 and green > blue + 60 and abs(red-green) < 40:
            return 'scope'
        if red > green + 60 and red > blue + 60:
            return 'scene'
        if green > red + 60 and green > blue + 60:
            return 'menu'
        if blue > red + 60 and blue > green + 60:
            return 'context'
        return 'transition'
    return [color(pixels[i:i+3]) for i in range(0, len(pixels), 3)]


class FixtureAudio(threading.Thread):
    fail_finish = False
    def __init__(self, path, device):
        super().__init__(daemon=True)
        self.path, self.error, self.started, self.device_name = path, None, 0, 'synthetic stereo'
        self.ready, self.stop_event = threading.Event(), threading.Event()

    def run(self):
        self.started = time.perf_counter()
        with wave.open(str(self.path), 'wb') as wav:
            wav.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
            wav.writeframes(struct.pack('<hh', 1200, -1200) * 48000)
        self.ready.set()
        self.stop_event.wait()

    def finish(self):
        self.stop_event.set()
        self.join(2)
        if self.fail_finish:
            raise RuntimeError('synthetic audio device disconnected')


@unittest.skipUnless(shutil.which('ffmpeg'), 'FFmpeg needed for real file validation')
class RecordingCompletion(unittest.TestCase):
    def clip(self, folder, read=None, stop=lambda: False, seconds=.2, audio=FixtureAudio):
        output = Path(folder) / 'gameplay.mp4'
        frame = r.Frame(64, 36, bytes((20, 40, 80, 255)) * 64 * 36, (1, 1, 1, 1), 1)
        count, warnings = r.record_clip(shutil.which('ffmpeg'), output, frame, 10, seconds,
                                      read or (lambda: frame), stop, audio_factory=audio, encoder='software')
        self.assertGreater(count, 0)
        result = subprocess.run([shutil.which('ffmpeg'), '-hide_banner', '-i', str(output),
            '-map', '0:v:0', '-map', '0:a:0', '-f', 'null', '-'], capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertRegex(result.stderr.decode(errors='replace'), r'Video:.*1920x1080',
                         'the saved gameplay stream must be Full HD, not silently reduced to 720p')
        self.assertFalse(list(Path(folder).glob('*-parts-*')), 'completed recordings leave no split video/audio')
        return output, warnings

    def test_immediate_stop_still_produces_one_playable_av_file(self):
        with tempfile.TemporaryDirectory() as folder:
            self.clip(folder, stop=lambda: True)

    def test_capture_exception_saves_frames_and_audio_instead_of_skipping_mux(self):
        def fail():
            raise RuntimeError('synthetic source disconnected')
        with tempfile.TemporaryDirectory() as folder:
            _, warnings = self.clip(folder, read=fail, seconds=0)
            self.assertTrue(any('source disconnected' in w for w in warnings))

    def test_audio_finish_error_keeps_existing_samples_and_video(self):
        class FailingAudio(FixtureAudio):
            fail_finish = True
        with tempfile.TemporaryDirectory() as folder:
            _, warnings = self.clip(folder, audio=FailingAudio)
            self.assertTrue(any('device disconnected' in w for w in warnings))

    def test_resolution_change_continues_in_natural_mode(self):
        frame = r.Frame(64, 36, bytes((20, 40, 80, 255)) * 64 * 36, (1, 1, 1, 1), 1)
        changed = r.Frame(128, 72, frame.pixels * 4, (1, 1, 1, 1), 1)
        with tempfile.TemporaryDirectory() as folder:
            renderer = r.NaturalView()
            try:
                output = Path(folder) / 'resize.mp4'
                count, warnings = r.record_clip(shutil.which('ffmpeg'), output, frame, 10, .3,
                    lambda: changed, lambda: False, renderer, no_audio=True, encoder='software')
                self.assertGreaterEqual(count, 3)
                self.assertFalse(warnings)
                check = subprocess.run([shutil.which('ffmpeg'), '-v', 'error', '-i', str(output),
                    '-map', '0:v:0', '-f', 'null', '-'], capture_output=True)
                self.assertEqual(check.returncode, 0, check.stderr)
            finally:
                renderer.close()

    def test_loading_stall_preserves_timeline_and_records_the_next_mission(self):
        initial = r.Frame(64, 36, bytes((20, 40, 80, 255)) * 64 * 36, (1, 1, 1, 1), 1)
        following = initial._replace(pixels=bytes((200, 20, 20, 255)) * 64 * 36)
        reads = 0
        def load():
            nonlocal reads
            reads += 1
            if reads == 1:
                time.sleep(2.3)  # Old recorder silently finalized after two seconds.
            return following
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / 'two-missions.mp4'
            began = time.monotonic()
            _, warnings = r.record_clip(shutil.which('ffmpeg'), output, initial, 10, 3.1,
                load, lambda: False, audio_factory=FixtureAudio, encoder='software')
            elapsed = time.monotonic() - began
            decoded = subprocess.run([shutil.which('ffmpeg'), '-v', 'error', '-i', str(output),
                '-vf', 'scale=1:1', '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1'], capture_output=True)
            self.assertEqual(decoded.returncode, 0, decoded.stderr)
            self.assertGreater(len(decoded.stdout) // 3 / 10, 2.8,
                               'loading time must not disappear and shift all later audio')
            self.assertLess(len(decoded.stdout) // 3 / 10, elapsed + .3)
            self.assertGreater(decoded.stdout[-1], decoded.stdout[-3] + 100,
                               'the new mission after the stall must be present')
            self.assertFalse(warnings)

    def native_clip(self, full=False):
        producer = native_producer()
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            ready, go = (folder / name for name in ('ready', 'go'))
            output = folder / 'session.mp4'
            source = subprocess.Popen([str(producer), str(ready), str(go), *(['--mirror'] if full else [])],
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            recorder = None
            try:
                deadline = time.monotonic() + 10
                while not ready.exists() and source.poll() is None and time.monotonic() < deadline:
                    time.sleep(.02)
                self.assertTrue(ready.exists(), 'production ABI producer did not start')
                recorder = subprocess.Popen([sys.executable, str(Path(r.__file__).resolve()), '--pid', str(source.pid),
                    '--immediate', '--no-audio', *([] if full else ['--game-only']), '--view', 'natural',
                    '--fps', '10', '--encoder', 'software', '--output', str(output)],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                # Release the fixture only once the real recorder has its first frame.
                lines = []
                started = threading.Event()
                def read_output():
                    for line in recorder.stdout:
                        lines.append(line)
                        if 'Recording ->' in line:
                            started.set()
                reader = threading.Thread(target=read_output, daemon=True)
                reader.start()
                self.assertTrue(started.wait(10), ''.join(lines))
                go.touch()
                source.wait(timeout=10)
                self.assertEqual(source.returncode, 0, source.stderr.read().decode(errors='replace'))
                self.assertIn('header=192 eye=268435584 mapping=536871360', source.stdout.read().decode())
                recorder_code = recorder.wait(timeout=30)
                reader.join(2)
                encoder_log = output.with_suffix('.ffmpeg.log')
                self.assertEqual(recorder_code, 0, ''.join(lines) +
                    (encoder_log.read_text(errors='replace') if encoder_log.exists() else ''))
                self.assertIn('Saved:', ''.join(lines))
                decoded = subprocess.run([shutil.which('ffmpeg'), '-v', 'error', '-i', str(output),
                    '-vf', 'scale=1:1', '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1'], capture_output=True)
                self.assertEqual(decoded.returncode, 0, decoded.stderr)
                self.assertGreater(len(decoded.stdout) // 3 / 10, 5.0,
                                   'the loading interval must remain in the saved timeline')
                marker = b''
                if full:
                    hud = subprocess.run([shutil.which('ffmpeg'), '-v', 'error', '-i', str(output),
                        '-vf', 'crop=240:80:80:900,scale=1:1', '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1'],
                        capture_output=True)
                    self.assertEqual(hud.returncode, 0, hud.stderr)
                    marker = hud.stdout
                return video_colors(decoded.stdout), marker
            finally:
                for process in (source, recorder):
                    if process is not None:
                        if process.poll() is None:
                            process.kill()
                        process.wait(timeout=10)
                        if process.stderr:
                            process.stderr.close()
                        if process.stdout:
                            process.stdout.close()

    def test_native_abi_cli_records_menus_scopes_loading_and_next_mission_in_one_file(self):
        colors, _ = self.native_clip()
        expected = ['scene', 'menu', 'context', 'scope', 'next_mission']
        self.assertTrue(all(kind in colors for kind in expected), colors)
        self.assertEqual(sorted(colors.index(kind) for kind in expected),
                         [colors.index(kind) for kind in expected], 'all native panels retain their order')
        self.assertGreaterEqual(colors.count('scope'), 20,
                                'the last valid scope image is held while native loading has no complete frame')
        self.assertEqual(colors[-1], 'next_mission', 'recording resumes after shutdown and a resolution change')

    def test_default_cli_keeps_hud_native_menus_and_damaged_mirror_in_one_file(self):
        colors, marker = self.native_clip(full=True)
        expected = ['composited_scene', 'menu', 'context', 'scope', 'next_mission']
        self.assertTrue(all(kind in colors for kind in expected), colors)
        self.assertEqual(sorted(colors.index(kind) for kind in expected),
                         [colors.index(kind) for kind in expected], 'default recording preserves native panel order')
        self.assertNotIn('scene', colors, 'default must not silently fall back to raw eye pixels and omit HUD')
        self.assertEqual(colors[0], 'composited_scene')
        self.assertEqual(colors[-1], 'next_mission')
        self.assertGreaterEqual(colors.count('composited_scene'), 25,
                                'hold the composited scene through both odd and oversized mirror responses')
        white = [all(value > 235 for value in marker[i:i+3]) for i in range(0, len(marker), 3)]
        self.assertTrue(white[0] and white[-1], 'the actual encoded video contains the host-only HUD marker')
        self.assertGreaterEqual(sum(white), 30, 'HUD stays present while incomplete mirror frames are held')
        self.assertTrue(any(not value for value in white), 'native panels replace the VR overlay instead of filming it')

    def test_default_cli_rejects_old_host_instead_of_silently_omitting_hud(self):
        producer = native_producer()
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            ready, go = (folder / name for name in ('ready', 'go'))
            output = folder / 'must-not-save-incomplete-gameplay.mp4'
            source = subprocess.Popen([str(producer), str(ready), str(go)],
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                deadline = time.monotonic() + 10
                while not ready.exists() and source.poll() is None and time.monotonic() < deadline:
                    time.sleep(.02)
                self.assertTrue(ready.exists(), 'production ABI producer did not start')
                recorder = subprocess.run([sys.executable, str(Path(r.__file__).resolve()), '--pid', str(source.pid),
                    '--immediate', '--no-audio', '--encoder', 'software', '--output', str(output)],
                    capture_output=True, text=True, timeout=20)
                self.assertEqual(recorder.returncode, 1, recorder.stdout + recorder.stderr)
                self.assertIn('current Hitman2VR launcher and host', recorder.stdout)
                self.assertFalse(output.exists(), 'raw native pixels cannot masquerade as complete HUD recording')
            finally:
                if source.poll() is None:
                    source.kill()
                source.wait(timeout=10)
                source.stdout.close()
                source.stderr.close()

    def test_existing_recording_is_never_overwritten(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / 'existing.mp4'
            output.write_bytes(b'existing recording')
            with self.assertRaisesRegex(RuntimeError, 'already exists'):
                r.record_clip(shutil.which('ffmpeg'), output, None, 30, 1, None, None)
            self.assertEqual(output.read_bytes(), b'existing recording')

if __name__ == '__main__':
    unittest.main(argv=[sys.argv[0]], testRunner=unittest.TextTestRunner(stream=sys.stdout))
