"""Exercise INI journal on temporary fixture files only; never opens a game."""
import pathlib, subprocess, sys, tempfile

exe = pathlib.Path(sys.argv[1]).resolve()
root = pathlib.Path(__file__).resolve().parents[2] / '.cache-build'
root.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(prefix='h2-gl-config-', dir=root) as directory:
    game = pathlib.Path(directory)
    ini = game / 'Hitman2.ini'
    original = b'DrawDll "RenderD3D.dll" ; original\r\nResolution 1920x1080\r\n'
    ini.write_bytes(original)
    def run(action, success=True):
        result = subprocess.run([str(exe), action, str(ini)], capture_output=True)
        assert (result.returncode == 0) == success, (action, result.returncode, result.stderr)
    run('stage')
    backup = game / '.hitman2-vr-gl-session' / 'active.ini'
    assert backup.read_bytes() == original
    assert b'DrawDll RenderOpenGL.dll ; original' in ini.read_bytes()
    run('stage', False)
    backup.write_bytes(b'DrawDll Wrong.dll\n');run('restore', False)
    assert b'RenderOpenGL.dll' in ini.read_bytes()
    backup.write_bytes(original)
    ini.write_bytes(ini.read_bytes().replace(b'1920x1080', b'1280x960'))
    run('restore')
    assert ini.read_bytes() == original.replace(b'1920x1080', b'1280x960')
    assert not backup.exists() and len(list(backup.parent.glob('backup-*.ini'))) == 1
    run('stage')
    foreign = ini.read_bytes().replace(b'RenderOpenGL.dll', b'ThirdParty.dll')
    ini.write_bytes(foreign); run('restore', False)
    assert ini.read_bytes() == foreign and backup.exists()
    ini.write_bytes(foreign.replace(b'ThirdParty.dll', b'RenderOpenGL.dll')); run('restore')
    assert b'DrawDll "RenderD3D.dll" ; original' in ini.read_bytes()
    duplicate = b'DrawDll One.dll\nDrawDll Two.dll\n'
    ini.write_bytes(duplicate); run('stage', False); assert ini.read_bytes() == duplicate
    text = 'DrawDll RenderD3D.dll\r\nGamma 1\r\n'
    ini.write_bytes(b'\xff\xfe' + text.encode('utf-16le')); run('stage'); run('restore')
    assert ini.read_bytes() == b'\xff\xfe' + text.encode('utf-16le')
print('H2 OpenGL INI journal: backup, conflicts, UTF-16 and owned-value restore PASS')
