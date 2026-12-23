"""Record Hitman 2: Silent Assassin VR as a continuous, rectilinear 1080p MP4."""
import argparse
import ctypes as C
from ctypes import wintypes
import json
from datetime import datetime
from pathlib import Path
import msvcrt
import math
import os
import re
import queue
from typing import NamedTuple
import shutil
import struct
import subprocess
import tempfile
import threading
import time
import wave
import winsound

MAGIC, VERSION = 0x48563248, 8
MAX_WIDTH, MAX_HEIGHT = 8192, 8192
HEADER_SIZE = 192
MAX_IMAGE = MAX_WIDTH * MAX_HEIGHT * 4
EYE_SIZE = (96 + MAX_IMAGE + 63) // 64 * 64  # src/shared/vr_ipc.hpp: alignas(64) EyeFrame
MAP_SIZE = HEADER_SIZE + 2 * EYE_SIZE
RECORDING_SIZE = (1920, 1080)
RECORDING_MAGIC, RECORDING_VERSION = 0x52325648, 1
RECORDING_MAX_WIDTH, RECORDING_MAX_HEIGHT = 2048, 1536
RECORDING_MAP_SIZE = 128 + RECORDING_MAX_WIDTH * RECORDING_MAX_HEIGHT * 4


def open_game_view(kernel, handle, pid):
    """Reject old layouts through the small committed header before a full view."""
    header = kernel.MapViewOfFile(handle, 4, 0, 0, 16)
    if not header:
        raise C.WinError(C.get_last_error())
    try:
        magic, version, size, owner = struct.unpack('<4I', C.string_at(header, 16))
    finally:
        kernel.UnmapViewOfFile(header)
    if not magic:
        return None
    if (magic, version, size, owner) != (MAGIC, VERSION, MAP_SIZE, pid):
        raise RuntimeError('Unsupported Hitman2 VR IPC layout; use the launcher, hosts and recorder from the same package.')
    address = kernel.MapViewOfFile(handle, 4, 0, 0, MAP_SIZE)
    if not address:
        raise RuntimeError('Cannot reserve a view of the Hitman2 VR frame transport; check available address space.')
    return address


class Frame(NamedTuple):
    width: int
    height: int
    pixels: bytes
    fov: tuple
    kind: int


class CompositorFrames:
    """Own the opt-in recorder request; the host publishes the complete VR view.

    This is separate from the read-only game transport. It never writes to a
    game/host mapping and never takes ownership of an existing recording.
    """
    def __init__(self, kernel, pid, eye, fps):
        self.kernel, self.pid, self.eye, self.fps = kernel, pid, eye, fps
        self.handle = self.address = None
        self.stop_event = threading.Event()
        self.thread = None
        kernel.GetTickCount.argtypes = []
        kernel.GetTickCount.restype = C.c_uint32
        kernel.CreateFileMappingW.argtypes = [C.c_void_p, C.c_void_p, C.c_uint32,
            C.c_uint32, C.c_uint32, C.c_wchar_p]
        kernel.CreateFileMappingW.restype = C.c_void_p
        self.handle = kernel.CreateFileMappingW(C.c_void_p(-1), None, 4, 0,
            RECORDING_MAP_SIZE, f'Local\\Hitman2VR-Recording-{pid}')
        if not self.handle:
            raise C.WinError(C.get_last_error())
        if C.get_last_error() == 183:  # ERROR_ALREADY_EXISTS
            kernel.CloseHandle(self.handle)
            self.handle = None
            raise RuntimeError('A Hitman2 recorder is already attached to this game.')
        self.address = kernel.MapViewOfFile(self.handle, 0xF001F, 0, 0, RECORDING_MAP_SIZE)
        if not self.address:
            self.close()
            raise C.WinError(C.get_last_error())
        C.memmove(self.address, struct.pack('<4I', RECORDING_MAGIC, RECORDING_VERSION,
            RECORDING_MAP_SIZE, pid), 16)
        self.publish_request()
        self.thread = threading.Thread(target=self.heartbeat, daemon=True)
        self.thread.start()

    def publish_request(self, stopping=False):
        base = self.address
        sequence = C.c_uint32.from_address(base + 16).value
        C.c_uint32.from_address(base + 16).value = (sequence + 1) & 0xffffffff
        C.memmove(base + 20, struct.pack('<7I', 0 if stopping else self.kernel.GetTickCount(),
            os.getpid(), self.eye, self.fps, *RECORDING_SIZE, 0), 28)
        C.c_uint32.from_address(base + 16).value = (sequence + 2) & 0xffffffff

    def heartbeat(self):
        while not self.stop_event.wait(.25):
            self.publish_request()

    def read(self, panel_tick=None, previous=None):
        base = self.address
        for _ in range(3):
            sequence = C.c_uint32.from_address(base + 64).value
            if not sequence or sequence & 1:
                continue
            host, tick, error, kind, width, height, stride = struct.unpack('<2Ii4I', C.string_at(base + 68, 28))
            frame_id = C.c_uint64.from_address(base + 96).value
            fov = struct.unpack('<4f', C.string_at(base + 112, 16))
            valid = (frame_id and kind == 1 and 0 < width <= RECORDING_MAX_WIDTH and
                     0 < height <= RECORDING_MAX_HEIGHT and stride == width * 4)
            # A GPU scene no longer updates the game's CPU eye slot. A
            # stale menu can therefore coexist with a live VR mirror.
            newer = panel_tick is None or 0 < ((tick - panel_tick) & 0xffffffff) < 0x80000000
            key = (host, sequence, frame_id)
            take = valid and newer and key != previous
            pixels = C.string_at(base + 128, stride * height) if take else b''
            if sequence != C.c_uint32.from_address(base + 64).value:
                continue
            fresh = host and tick and ((self.kernel.GetTickCount() - tick) & 0xffffffff) <= 2000
            if fresh and error:
                raise RuntimeError(f'Complete VR/HUD recording failed (host error {error}). '
                    'The recording parts are preserved; see Hitman2VRHost.log.')
            if fresh and take:
                self.key = key
                return True, Frame(width, height, pixels, fov, kind)
            return bool(fresh), None
        return False, None

    def stop(self):
        self.stop_event.set()
        if self.thread:
            self.thread.join(timeout=1)
        if self.address and (not self.thread or not self.thread.is_alive()):
            self.publish_request(stopping=True)

    def close(self):
        self.stop()
        if self.address:
            self.kernel.UnmapViewOfFile(self.address)
            self.address = None
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None


def video_rect(frame, horizontal_fov=90, output=RECORDING_SIZE):
    """Crop in projection tangent space, not in texture pixel aspect space."""
    width, height = frame.width, frame.height
    ow, oh = output
    source = (0, 0, width, height)
    if frame.kind == 1 and len(frame.fov) == 4 and all(
            math.isfinite(v) and .01 < v <= 10 for v in frame.fov):
        left, right, up, down = frame.fov
        aspect = ow / oh
        tangent = min(math.tan(math.radians(horizontal_fov) / 2),
                      left, right, up * aspect, down * aspect)
        x0 = round(width * (left - tangent) / (left + right))
        x1 = round(width * (left + tangent) / (left + right))
        y0 = round(height * (up - tangent / aspect) / (up + down))
        y1 = round(height * (up + tangent / aspect) / (up + down))
        source = (x0, y0, max(1, x1 - x0), max(1, y1 - y0))
        return source, (0, 0, ow, oh)
    # Native menus and fullscreen scopes already have ordinary image geometry.
    scale = min(ow / width, oh / height)
    dw, dh = round(width * scale), round(height * scale)
    return source, ((ow - dw) // 2, (oh - dh) // 2, dw, dh)


class BitmapInfo(C.Structure):
    _fields_ = [('size', C.c_uint32), ('width', C.c_int32), ('height', C.c_int32),
                ('planes', C.c_uint16), ('bits', C.c_uint16),
                ('compression', C.c_uint32), ('image_bytes', C.c_uint32),
                ('xppm', C.c_int32), ('yppm', C.c_int32),
                ('used', C.c_uint32), ('important', C.c_uint32)]

    @classmethod
    def bgra(cls, width, height):
        return cls(C.sizeof(cls), width, -height, 1, 32, 0, width * height * 4, 0, 0, 0, 0)


class NaturalView:
    """Native Windows resampling, without adding a Python imaging dependency."""
    def __init__(self, horizontal_fov=90, output=RECORDING_SIZE, projection=True):
        self.horizontal_fov, self.output = horizontal_fov, output
        self.projection = projection
        self.dc = self.bitmap = self.previous = None
        self.bits = C.c_void_p()
        self.gdi = g = C.WinDLL('gdi32', use_last_error=True)
        g.CreateCompatibleDC.argtypes = [C.c_void_p]
        g.CreateCompatibleDC.restype = C.c_void_p
        g.CreateDIBSection.argtypes = [C.c_void_p, C.POINTER(BitmapInfo), C.c_uint,
                                      C.POINTER(C.c_void_p), C.c_void_p, C.c_uint32]
        g.CreateDIBSection.restype = C.c_void_p
        g.SelectObject.argtypes = [C.c_void_p, C.c_void_p]
        g.SelectObject.restype = C.c_void_p
        g.DeleteObject.argtypes = g.DeleteDC.argtypes = [C.c_void_p]
        g.SetStretchBltMode.argtypes = [C.c_void_p, C.c_int]
        g.SetBrushOrgEx.argtypes = [C.c_void_p, C.c_int, C.c_int, C.c_void_p]
        g.PatBlt.argtypes = [C.c_void_p] + [C.c_int] * 4 + [C.c_uint32]
        g.StretchDIBits.argtypes = ([C.c_void_p] + [C.c_int] * 8 +
                                    [C.c_void_p, C.POINTER(BitmapInfo), C.c_uint, C.c_uint32])
        self.dc = g.CreateCompatibleDC(None)
        if self.dc:
            info = BitmapInfo.bgra(*output)
            self.bitmap = g.CreateDIBSection(self.dc, C.byref(info), 0, C.byref(self.bits), None, 0)
        if not self.dc or not self.bitmap or not self.bits.value:
            self.close()
            raise RuntimeError('Cannot allocate the recording projection buffer.')
        self.previous = g.SelectObject(self.dc, self.bitmap)
        g.SetStretchBltMode(self.dc, 3)  # COLORONCOLOR keeps 4K menu reads within one 60 Hz slot.
        g.SetBrushOrgEx(self.dc, 0, 0, None)

    def transform(self, frame, address=None):
        source, destination = video_rect(frame if self.projection else frame._replace(kind=0),
                                         self.horizontal_fov, self.output)
        if (frame.width, frame.height) == self.output and source == (0, 0, *self.output) and destination == source:
            return C.string_at(address, frame.width * frame.height * 4) if address else frame.pixels
        info = BitmapInfo.bgra(frame.width, frame.height)
        ow, oh = self.output
        self.gdi.PatBlt(self.dc, 0, 0, ow, oh, 0x42)  # BLACKNESS clears letterboxing.
        result = self.gdi.StretchDIBits(self.dc, *destination, *source,
            address or C.cast(C.c_char_p(frame.pixels), C.c_void_p), C.byref(info), 0, 0xCC0020)
        if result in (0, -1):
            raise RuntimeError('Cannot resample the recording frame.')
        self.gdi.GdiFlush()
        # The DIB now owns a private copy. Validate the game sequence
        # before spending more time packing the frame for the writer.
        return self.bits if address else C.string_at(self.bits, ow * oh * 4)

    def close(self):
        if self.dc and self.previous:
            self.gdi.SelectObject(self.dc, self.previous)
        if self.bitmap:
            self.gdi.DeleteObject(self.bitmap)
        if self.dc:
            self.gdi.DeleteDC(self.dc)
        self.dc = self.bitmap = self.previous = None


def audio_modules():
    try:
        import soundcard
        import numpy
        return soundcard, numpy
    except ImportError as error:
        raise RuntimeError('For system audio install: python -m pip install SoundCard') from error


class AudioClock:
    """Keep loopback sample positions on the same monotonic clock as video."""
    def __init__(self):
        self.samples = 0
        self.adjustment = 0

    def write(self, wav, pcm, elapsed):
        # A device can stop delivering packets in a silent loading screen.
        # Ignore normal WASAPI buffering and short scheduling jitter.
        count = len(pcm) // 4
        error = round(elapsed * 48000) - (self.samples + count)
        if error > 2400:
            while error:
                gap = min(error, 48000)
                wav.writeframesraw(bytes(gap * 4))
                self.samples += gap
                self.adjustment += gap
                error -= gap
        elif error < -2400:
            trim = min(-error, count)
            pcm = pcm[trim * 4:]
            count -= trim
            self.adjustment -= trim
        wav.writeframesraw(pcm)
        self.samples += count


class SystemAudio(threading.Thread):
    """WASAPI loopback of the selected output; never records a microphone."""
    def __init__(self, path, device):
        # SoundCard initializes its module-wide COM library on the importing
        # thread. Keep that on main; the capture worker initializes COM itself.
        audio_modules()
        super().__init__(daemon=True)
        self.path, self.device = path, device
        self.clock = AudioClock()
        self.ready, self.stop_event = threading.Event(), threading.Event()
        self.error, self.started, self.device_name = None, 0, ''

    def run(self):
        ole = C.OleDLL('ole32')
        initialized = False
        try:
            ole.CoInitializeEx(None, 0)
            initialized = True
            import soundcard as sc
            import numpy as np
            speaker = sc.get_speaker(self.device) if self.device else sc.default_speaker()
            if speaker is None:
                raise RuntimeError('No audio output device found.')
            self.device_name = speaker.name
            loopback = sc.get_microphone(speaker.id, include_loopback=True)
            with wave.open(str(self.path), 'wb') as wav:
                wav.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
                with loopback.recorder(samplerate=48000, channels=2, blocksize=960) as recorder:
                    self.started = time.perf_counter()
                    self.ready.set()
                    while not self.stop_event.is_set():
                        samples = recorder.record(numframes=None)
                        if self.stop_event.is_set():
                            break
                        elapsed = time.perf_counter() - self.started
                        pcm = (np.clip(samples, -1, 1) * 32767).astype('<i2').tobytes()
                        self.clock.write(wav, pcm, elapsed)
        except Exception as error:
            self.error = str(error)
        finally:
            self.ready.set()
            if initialized:
                ole.CoUninitialize()

    def finish(self):
        self.stop_event.set()
        self.join(timeout=5)
        if self.is_alive() or self.error:
            raise RuntimeError(f'Audio capture failed: {self.error or "device did not stop"}; files: {self.path.parent}')


def snapshot(address, eye, metadata_only_scene=False, view=None, cursor=None):
    base = address + HEADER_SIZE + eye * EYE_SIZE
    for _ in range(3):
        sequence = C.c_uint32.from_address(base).value
        if not sequence or sequence & 1:
            continue
        width, height, stride, tick = struct.unpack('<4I', C.string_at(base + 16, 16))
        if not (0 < width <= MAX_WIDTH and 0 < height <= MAX_HEIGHT and stride == width * 4):
            return None
        frame_id = C.c_uint64.from_address(base + 32).value
        fov = struct.unpack('<4f', C.string_at(base + 76, 16))
        kind = C.c_uint32.from_address(base + 92).value
        if not frame_id or kind not in (1, 2, 3, 4):
            return None
        # The complete compositor already supplies scene pixels. Inspect its
        # native mode without copying a second full eye every recording frame.
        if metadata_only_scene and kind == 1:
            frame = Frame(width, height, b'', fov, kind)
        elif view:
            # Scale directly from the shared DIB, then validate the sequence.
            # Only the final 1080p frame needs an owned copy.
            pixels = view.transform(Frame(width, height, b'', fov, kind), base + 96)
            frame = Frame(*view.output, pixels, (), kind)
        else:
            frame = Frame(width, height, C.string_at(base + 96, stride * height), fov, kind)
        if sequence == C.c_uint32.from_address(base).value:
            if cursor is not None:
                cursor.native_key = sequence
            if isinstance(frame.pixels, C.c_void_p):
                frame = frame._replace(pixels=C.string_at(frame.pixels, frame.width * frame.height * 4))
            return frame
    return None


class FrameSource:
    """Read each publication at most once, including GPU-only scene transitions."""
    def __init__(self, address, eye, mirror, view):
        self.address, self.eye, self.mirror, self.view = address, eye, mirror, view
        self.native_key = self.mirror_key = None
        self.ready = mirror is None

    def read(self):
        # Monoscopic panels (including scopes) always publish to eye zero.
        eye = 0 if self.mirror else self.eye
        base = self.address + HEADER_SIZE + eye * EYE_SIZE
        seq = C.c_uint32.from_address(base)
        key = seq.value
        stable = key and not key & 1
        kind = C.c_uint32.from_address(base + 92).value if stable else 0
        panel = kind in (2, 3, 4)
        tick = C.c_uint32.from_address(base + 28).value if panel else None
        if seq.value != key:
            return None
        if self.mirror:
            ready, frame = self.mirror.read(tick, self.mirror_key)
            self.ready |= ready
            if frame:
                self.mirror_key = self.mirror.key
                if panel:
                    self.native_key = key
                return frame
            if not panel or not self.ready:
                return None
        if not stable or key == self.native_key:
            return None
        frame = snapshot(self.address, eye, bool(self.mirror), self.view, self)
        return frame if frame and frame.pixels else None


def encoder_args(encoder):
    if encoder == 'nvenc':
        return ['-c:v', 'h264_nvenc', '-preset', 'p3', '-bf', '0', '-rc', 'vbr', '-cq', '20',
                '-b:v', '12M', '-maxrate', '24M', '-bufsize', '24M']
    return ['-c:v', 'libx264', '-preset', 'ultrafast', '-crf', '18', '-threads', '4']


def select_encoder(ffmpeg, requested):
    """Probe the real driver, not just FFmpeg's compiled encoder list."""
    if requested == 'software':
        return 'software'
    probe = subprocess.run([ffmpeg, '-hide_banner', '-loglevel', 'error',
        '-f', 'lavfi', '-i', 'color=c=black:s=1920x1080:r=30', '-frames:v', '1',
        *encoder_args('nvenc'), '-pix_fmt', 'yuv420p', '-f', 'null', '-'],
        capture_output=True, timeout=20, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    if probe.returncode == 0:
        return 'nvenc'
    reason = probe.stderr.decode(errors='replace').strip()
    if requested == 'nvenc':
        raise RuntimeError(f'NVIDIA hardware encoder unavailable: {reason}')
    print('NVIDIA encoder unavailable; using software H.264.', flush=True)
    return 'software'


def find_ffmpeg(software=False):
    if software:
        # VD's minimal binary provides NVENC but does not compile libx264.
        # Keep software encoding on the regular full FFmpeg installation.
        return shutil.which('ffmpeg')
    # Some old FFmpeg builds expose an NVENC API unsupported by new drivers.
    # An existing optional Streamer installation supplies another encoder;
    # discover its actual Windows program folders, without assuming a drive.
    for key in ('ProgramW6432', 'ProgramFiles', 'ProgramFiles(x86)'):
        value = os.environ.get(key)
        if not value or not Path(value).is_absolute():
            continue
        installed = Path(value) / 'Virtual Desktop Streamer' / 'ffmpeg.exe'
        if installed.is_file():
            return str(installed)
    return shutil.which('ffmpeg')


def launcher_audio_device(pid, explicit, folder, kernel, wait_seconds=3):
    """Follow only this game's fresh, verified process audio route."""
    if explicit:
        return explicit
    folder = Path(folder)
    candidates = [folder / 'Hitman2VR-audio-status.json']
    candidates.extend(folder.glob('dist-vr-hitman2-*/Hitman2VR-audio-status.json'))
    if folder.name.startswith('dist-vr-hitman2-'):
        candidates.append(folder.parent / 'Hitman2VR-audio-status.json')
    deadline = time.perf_counter() + wait_seconds
    while True:
        pending = False
        for path in candidates:
            try:
                info = path.stat()
                age = time.time() - info.st_mtime
                # NTFS and the process wall clock can briefly disagree by a
                # few milliseconds immediately after a new status is written.
                if info.st_size > 65536 or not -.1 <= age <= 5:
                    continue
                state = json.loads(path.read_text(encoding='utf-8-sig'))
                if not isinstance(state, dict) or state.get('gamePid') != pid or state.get('phase') != 'running':
                    continue
                actual = state.get('device', '')
                if state.get('verified') is True and isinstance(actual, str) and actual.strip():
                    print('Audio follows the game: ' + actual, flush=True)
                    return actual
                pending = True
            except (OSError, ValueError, TypeError):
                continue
        if not pending or time.perf_counter() >= deadline:
            return ''
        time.sleep(.1)


def recorded_duration(ffmpeg, video):
    """Probe the finalized MKV with the same FFmpeg; ffprobe is not required."""
    probe = subprocess.run([ffmpeg, '-nostdin', '-hide_banner', '-i', str(video)],
                           capture_output=True, text=True, errors='replace', timeout=30,
                           creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    match = re.search(r'Duration: (\d+):(\d+):(\d+(?:\.\d+)?)', probe.stderr)
    if not match:
        raise RuntimeError(f'Cannot determine video duration; captured parts preserved: {video.parent}')
    hours, minutes, seconds = map(float, match.groups())
    duration = hours * 3600 + minutes * 60 + seconds
    if not math.isfinite(duration) or duration <= 0:
        raise RuntimeError(f'Invalid video duration; captured parts preserved: {video.parent}')
    return duration


class VideoWriter(threading.Thread):
    """Keep encoder stalls out of frame acquisition, with bounded memory."""
    def __init__(self, pipe):
        super().__init__(daemon=True)
        self.pipe = pipe
        self.pending = queue.Queue(maxsize=16)
        self.frames = self.sources = self.overruns = 0
        self.error = None

    def submit(self, slot, pixels):
        if self.error:
            raise self.error
        try:
            self.pending.put_nowait((slot, pixels))
        except queue.Full:
            self.overruns += 1

    def run(self):
        try:
            previous = None
            while True:
                slot, pixels = self.pending.get()
                # Input timestamps are integer frame positions. Only an
                # actual source gap extends the previous complete picture.
                while self.frames < slot and previous is not None:
                    self.pipe.write(previous)
                    self.frames += 1
                if pixels is None:
                    break
                self.pipe.write(pixels)
                previous = pixels
                self.frames += 1
                self.sources += 1
        except Exception as error:
            self.error = error

    def finish(self, slots, process):
        deadline = time.perf_counter() + 30
        while self.is_alive() and time.perf_counter() < deadline:
            try:
                self.pending.put((slots, None), timeout=.1)
                break
            except queue.Full:
                continue
        self.join(max(0, deadline - time.perf_counter()))
        if self.is_alive():
            process.kill()
            self.join(5)
            self.error = RuntimeError('Video writer timed out')


def record_clip(ffmpeg, output, frame, fps, seconds, read_frame, stop_requested,
                normalizer=None, audio_device='', no_audio=False, audio_factory=SystemAudio,
                encoder='software', capture_finished=None):
    """Always finish captured frames, including after a device/pipe failure."""
    output = Path(output).resolve()
    if output.exists():
        raise RuntimeError(f'Output already exists: {output}. Choose another filename.')
    output.parent.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=output.stem + '-parts-', dir=output.parent))
    video, completed = work / 'video.mkv', work / 'completed.mp4'
    audio = process = None
    frames, warnings = 0, []
    published = False
    width, height = normalizer.output if normalizer else frame[:2]
    log_path = output.with_suffix('.ffmpeg.log')
    with log_path.open('wb') as log:
        try:
            if not no_audio:
                audio = audio_factory(work / 'audio.wav', audio_device)
                audio.start()
                if not audio.ready.wait(timeout=10) or audio.error:
                    raise RuntimeError(f'Cannot start system audio: {audio.error or "timeout"}. Try -ListAudioDevices or select -AudioDevice.')
            process = subprocess.Popen([
                ffmpeg, '-hide_banner', '-loglevel', 'warning', '-n',
                '-f', 'rawvideo', '-pixel_format', 'bgra', '-video_size', f'{width}x{height}',
                '-framerate', str(fps), '-i', 'pipe:0', '-an', '-filter_threads', '2',
                '-vf', ('setsar=1' if (width, height) == RECORDING_SIZE else
                        'scale=1920:1080:force_original_aspect_ratio=decrease,pad=1920:1080:(ow-iw)/2:(oh-ih)/2,setsar=1'),
                *encoder_args(encoder), '-pix_fmt', 'yuv420p', str(video)
            ], stdin=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
            print(f'Recording -> {output}\nVideo: 1920x1080, {fps} FPS, {encoder}. Audio: {audio.device_name if audio else "disabled"}', flush=True)
            writer = VideoWriter(process.stdin)
            writer.start()
            # On Windows, Python 3.12 monotonic() can tick only every 15.625 ms.
            # QPC resolves individual slots and shares an epoch with loopback.
            started = time.perf_counter()
            failure = None
            slot = 0
            try:
                while True:
                    if frame is not None:
                        if not normalizer and frame[:2] != (width, height):
                            warnings.append('Raw eye resolution changed; saved the clip up to that point. Use natural view for continuous recording.')
                            break
                        pixels = normalizer.transform(frame) if normalizer else frame.pixels
                        writer.submit(slot, pixels)
                    if writer.error:
                        raise writer.error
                    if audio and audio.error:
                        raise RuntimeError(f'Audio capture stopped: {audio.error}')
                    slot += 1
                    deadline = started + slot / fps
                    if seconds:
                        deadline = min(deadline, started + seconds)
                    # Start looking before the output deadline. A 4K DIB may
                    # still be under publication when the recorder wakes.
                    lead = min(.006, .36 / fps) if normalizer else 0
                    if seconds and slot >= seconds * fps:
                        lead = 0
                    time.sleep(max(0, deadline - lead - time.perf_counter()))
                    now = time.perf_counter()
                    if stop_requested() or (seconds and now - started >= seconds):
                        break
                    frame = read_frame()
                    # Allow a late GPU publication a small fraction of a slot.
                    while frame is None and time.perf_counter() < deadline + min(.009, .55 / fps):
                        time.sleep(.0005)
                        frame = read_frame()
                    slot = max(slot, int((time.perf_counter() - started) * fps))
                    if seconds and slot >= math.ceil(seconds * fps):
                        break
            except KeyboardInterrupt:
                pass
            except Exception as error:
                failure = error
            finally:
                elapsed = time.perf_counter() - started
                slots = max(1, round((min(elapsed, seconds) if seconds else elapsed) * fps))
                if audio:
                    audio.stop_event.set()
                if capture_finished:
                    capture_finished()
                writer.finish(slots, process)
                frames = writer.frames
                failure = failure or writer.error
                stats = (f'Output {frames} frames, {writer.sources} fresh source frames, '
                         f'{frames - writer.sources} held, {writer.overruns} encoder overruns, '
                         f'{elapsed:.3f}s elapsed at {fps} FPS')
                print(stats, flush=True)
                log.write((stats + '\n').encode())
                log.flush()
                try:
                    process.stdin.close()
                except OSError as error:
                    failure = failure or error
                try:
                    process.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    failure = failure or RuntimeError('Video encoder did not finish in time')
            if not frames:
                raise RuntimeError(f'No video frames were encoded. See {log_path}') from failure
            if failure or process.returncode:
                warnings.append(f'Recording interrupted: {failure or "video encoder error"}. Preserved the playable part.')
            if audio:
                try:
                    audio.finish()
                except RuntimeError as error:
                    warnings.append(str(error))
                if audio.is_alive():
                    raise RuntimeError(f'Audio device did not release its file; captured parts preserved: {work}')
            duration = recorded_duration(ffmpeg, video) if failure or process.returncode else frames / fps
            if audio and hasattr(audio, 'clock'):
                log.write(f'Audio clock correction {audio.clock.adjustment} samples at 48000 Hz\n'.encode())
                log.flush()
            command = [ffmpeg, '-nostdin', '-hide_banner', '-loglevel', 'warning', '-n', '-i', str(video)]
            have_audio = False
            if audio and audio.path.exists():
                try:
                    with wave.open(str(audio.path), 'rb') as wav:
                        have_audio = wav.getnframes() > 0
                except (wave.Error, EOFError, OSError) as error:
                    warnings.append(f'Cannot read captured audio: {error}')
            if have_audio:
                command += ['-ss', str(max(0, started - audio.started)), '-i', str(audio.path),
                            '-map', '0:v:0', '-map', '1:a:0', '-c:a', 'aac', '-b:a', '192k',
                            # An explicit end avoids unbounded apad/shortest muxing.
                            '-af', 'apad', '-t', str(duration)]
            else:
                command += ['-map', '0:v:0', '-an']
                if audio:
                    warnings.append('Audio device supplied no samples; saved video without audio.')
            command += ['-c:v', 'copy', '-video_track_timescale', str(fps), '-movflags', '+faststart', str(completed)]
            print('Saving gameplay MP4... Keep this window open until Saved: appears.', flush=True)
            try:
                result = subprocess.run(command, stderr=log, timeout=max(120, duration * 2),
                                        creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
            except subprocess.TimeoutExpired as error:
                raise RuntimeError(f'MP4 finalization timed out; captured parts preserved: {work}. See {log_path}') from error
            if result.returncode:
                raise RuntimeError(f'Cannot finish gameplay MP4. See {log_path}; captured parts preserved: {work}')
            # Windows rename is atomic and refuses an existing destination.
            os.rename(completed, output)
            published = True
        finally:
            if audio:
                audio.stop_event.set()
                audio.join(timeout=5)
            if process and process.poll() is None:
                process.terminate()
                process.wait(timeout=10)
            # Remove only our known temporary files, after success or if nothing
            # was ever captured. Never remove recoverable data after an error.
            if published or not frames:
                for part in (video, completed, work / 'audio.wav'):
                    if part.exists() and not (audio and audio.is_alive()):
                        part.unlink()
                if not any(work.iterdir()):
                    work.rmdir()
    for warning in warnings:
        print(f'Warning: {warning}', flush=True)
    print(f'Saved: {output}', flush=True)
    return frames, warnings


def recorder_signal(kind, device):
    tones = {'start': (900, 1200), 'stop': (1200, 900), 'error': (350, 350)}[kind]
    try:
        sc, np = audio_modules()
        ole = C.OleDLL('ole32')
        ole.CoInitializeEx(None, 0)
        try:
            speaker = sc.get_speaker(device) if device else sc.default_speaker()
            segments = []
            t = np.arange(3840) / 48000
            envelope = np.minimum(1, np.minimum(t / .008, (.08 - t) / .008))
            for hz in tones:
                segments.extend((.14 * np.sin(2 * np.pi * hz * t) * envelope, np.zeros(1440)))
            samples = np.concatenate(segments)
            # SoundCard queues the last block. Keep the stream alive so the
            # endpoint can finish the cue before loopback begins.
            with speaker.player(samplerate=48000, channels=2, blocksize=960) as player:
                started = time.perf_counter()
                player.play(samples)
                time.sleep(max(.05, len(samples) / 48000 - (time.perf_counter() - started) + .05))
        finally:
            ole.CoUninitialize()
        return
    except Exception:
        # The optional signal must never prevent starting or saving a clip.
        pass
    try:
        for hz in tones:
            winsound.Beep(hz, 80)
    except RuntimeError:
        pass


class RecordingHotkeys:
    """Own the two system-wide shortcuts on the recorder's main thread."""
    keys = {1: 0x79, 2: 0x7a}  # F10, F11
    message_id = 0x0312  # WM_HOTKEY

    def __init__(self):
        self.user = C.WinDLL('user32', use_last_error=True)
        self.user.RegisterHotKey.argtypes = [wintypes.HWND, C.c_int, C.c_uint, C.c_uint]
        self.user.UnregisterHotKey.argtypes = [wintypes.HWND, C.c_int]
        self.user.PeekMessageW.argtypes = [C.POINTER(wintypes.MSG), wintypes.HWND, C.c_uint, C.c_uint, C.c_uint]
        self.user.GetAsyncKeyState.argtypes = [C.c_int]
        self.user.GetAsyncKeyState.restype = C.c_short
        self.registered = []
        self.held = set()
        self.last = {}

    def __enter__(self):
        for action, key in self.keys.items():
            if not self.user.RegisterHotKey(None, action, 0x4004, key):  # SHIFT | NOREPEAT
                error = C.WinError(C.get_last_error())
                self.__exit__()
                raise RuntimeError(f'Cannot register Shift+F{action + 9}: {error}') from error
            self.registered.append(action)
        return self

    def __exit__(self, *_):
        for action in self.registered:
            self.user.UnregisterHotKey(None, action)
        self.registered.clear()

    def events(self):
        message = wintypes.MSG()
        pending = []
        while self.user.PeekMessageW(C.byref(message), None, self.message_id, self.message_id, 1):
            if message.wParam in self.keys:
                pending.append(message.wParam)
        # Exclusive fullscreen can consume the shortcut message. Check just
        # these chords as well, and count held keys only once.
        def down(vk):
            return self.user.GetAsyncKeyState(vk) & 0x8000

        shift_only = down(0x10) and not any(down(vk) for vk in (0x11, 0x12, 0x5b, 0x5c))
        held = {action for action, key in self.keys.items() if down(key)}
        if shift_only:
            pending.extend(sorted(held - self.held))
        self.held = held
        now = time.perf_counter()
        for action in pending:
            if action not in self.last or now - self.last[action] >= .15:
                self.last[action] = now
                yield action


def console_stop():
    return bool(msvcrt.kbhit() and msvcrt.getwch() in ('\r', 'q', 'Q'))


def run_hotkeys(game_over, capture, one_clip=False):
    stop = threading.Event()
    worker = None

    def run():
        try:
            capture(stop.is_set)
        except Exception as error:
            print(f'Recording failed: {error}', flush=True)
            recorder_signal('error', '')

    with RecordingHotkeys() as keys:
        print('Ready. Shift+F10 starts recording. Shift+F11 stops and saves. Q exits.', flush=True)
        try:
            while not game_over() and not console_stop():
                if worker and not worker.is_alive():
                    worker.join()
                    if one_clip:
                        return
                    worker = None
                    print('Ready for Shift+F10.', flush=True)
                for action in keys.events():
                    if action == 1 and worker is None:
                        stop.clear()
                        worker = threading.Thread(target=run)
                        worker.start()
                    elif action == 2 and worker:
                        stop.set()
                time.sleep(.01)
        finally:
            stop.set()
            if worker:
                worker.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pid', type=int)
    parser.add_argument('--immediate', action='store_true', help='Single unattended clip without hotkeys')
    parser.add_argument('--eye', choices=('left', 'right'), default='left')
    parser.add_argument('--fps', type=int, choices=range(1, 61), default=60)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--view', choices=('natural', 'raw'), default='natural')
    parser.add_argument('--horizontal-fov', type=float, default=90)
    parser.add_argument('--seconds', type=float, default=0)
    parser.add_argument('--audio-device', default='')
    parser.add_argument('--list-audio-devices', action='store_true')
    parser.add_argument('--no-audio', action='store_true')
    parser.add_argument('--encoder', choices=('auto', 'software', 'nvenc'), default='auto')
    parser.add_argument('--game-only', action='store_true', help='Diagnostic native-image capture without VR HUD')
    args = parser.parse_args()
    if not 50 <= args.horizontal_fov <= 120:
        parser.error('--horizontal-fov must be between 50 and 120 degrees')
    if not math.isfinite(args.seconds) or args.seconds < 0:
        parser.error('--seconds must be zero or a positive duration')
    if args.list_audio_devices:
        import soundcard as sc
        for device in sc.all_speakers():
            print(device.name)
        return
    if not args.pid:
        parser.error('--pid is required for recording')
    ffmpeg = find_ffmpeg(software=args.encoder == 'software')
    if not ffmpeg:
        raise RuntimeError('Install FFmpeg and add it to PATH.')
    encoder = select_encoder(ffmpeg, args.encoder)
    if encoder == 'software':
        ffmpeg = find_ffmpeg(software=True)
        if not ffmpeg:
            raise RuntimeError('Software capture needs a full FFmpeg installation with libx264 in PATH.')
    kernel = C.WinDLL('kernel32', use_last_error=True)
    kernel.OpenFileMappingW.argtypes = [C.c_uint32, C.c_int, C.c_wchar_p]
    kernel.OpenFileMappingW.restype = C.c_void_p
    kernel.MapViewOfFile.argtypes = [C.c_void_p, C.c_uint32, C.c_uint32, C.c_uint32, C.c_size_t]
    kernel.MapViewOfFile.restype = C.c_void_p
    kernel.UnmapViewOfFile.argtypes = [C.c_void_p]
    kernel.CloseHandle.argtypes = [C.c_void_p]
    kernel.OpenProcess.argtypes = [C.c_uint32, C.c_int, C.c_uint32]
    kernel.OpenProcess.restype = C.c_void_p
    kernel.WaitForSingleObject.argtypes = [C.c_void_p, C.c_uint32]
    kernel.WaitForSingleObject.restype = C.c_uint32
    game = kernel.OpenProcess(0x00100000, False, args.pid)  # SYNCHRONIZE only
    if not game:
        raise C.WinError(C.get_last_error())

    def game_over():
        result = kernel.WaitForSingleObject(game, 0)
        if result == 0xffffffff:
            raise C.WinError(C.get_last_error())
        return result == 0

    manual = not args.immediate and not args.seconds
    try:
        if manual:
            try:
                audio_modules()  # Initialize the shared COM library on this thread.
            except RuntimeError:
                if not args.no_audio:
                    raise
            run_hotkeys(game_over, lambda stop: record_session(
                args, ffmpeg, encoder, kernel, lambda: stop() or game_over(), True), bool(args.output))
        else:
            record_session(args, ffmpeg, encoder, kernel, lambda: game_over() or console_stop(), False)
    finally:
        kernel.CloseHandle(game)


def record_session(args, ffmpeg, encoder, kernel, stop_requested, cues):
    handle = address = compositor = normalizer = None
    try:
        eye = 0 if args.eye == 'left' else 1
        print('Waiting for Hitman2 VR frames...', flush=True)
        while not address:
            if stop_requested():
                return
            if not handle:
                handle = kernel.OpenFileMappingW(4, False, f'Local\\Hitman2VR-{args.pid}')
            if handle:
                address = open_game_view(kernel, handle, args.pid)
            if not address:
                time.sleep(.03)
        normalizer = NaturalView(args.horizontal_fov, projection=args.view == 'natural')
        if not args.game_only:
            compositor = CompositorFrames(kernel, args.pid, eye, args.fps)
        source = FrameSource(address, eye, compositor, normalizer)
        deadline = time.perf_counter() + 10
        frame = None
        while frame is None:
            if stop_requested():
                return
            frame = source.read()
            if frame is None:
                if not source.ready and time.perf_counter() >= deadline:
                    raise RuntimeError('No VR recording response. Use the current Hitman2VR launcher and host.')
                time.sleep(.01)
        script_folder = Path(__file__).resolve().parent
        recording_folder = script_folder.parent if script_folder.name == 'scripts' else script_folder
        audio_device = args.audio_device
        if not args.no_audio or cues:
            audio_device = launcher_audio_device(args.pid, audio_device, recording_folder, kernel)
        output = args.output or recording_folder / 'recordings' / (
            datetime.now().strftime('Hitman2-%Y%m%d-%H%M%S-%f-') + f'{args.pid}-{args.eye}-{args.view}.mp4')
        if stop_requested():
            return
        if cues:
            recorder_signal('start', audio_device)

        def finished():
            if compositor:
                compositor.stop()
            if cues:
                recorder_signal('stop', audio_device)
        record_clip(ffmpeg, output, source.read() or frame, args.fps, args.seconds,
                    source.read, stop_requested, normalizer, audio_device, args.no_audio,
                    encoder=encoder, capture_finished=finished)
    finally:
        if compositor:
            compositor.close()
        if normalizer:
            normalizer.close()
        if address:
            kernel.UnmapViewOfFile(address)
        if handle:
            kernel.CloseHandle(handle)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        print('Recording cancelled.')
        raise SystemExit(0)
    except (OSError, RuntimeError) as error:
        print(f'Recording failed: {error}')
        raise SystemExit(1)
