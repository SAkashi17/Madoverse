#!/usr/bin/env python3
"""Camera-free acquisition checks using generated board images and nonexistent devices."""
import hashlib
import json
import os
import sys
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]


def png(path, checkerboard):
    width, height, margin, square = 560, 440, 80, 40
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            inside = margin <= x < margin + 10*square and margin <= y < margin + 7*square
            black = checkerboard and inside and ((x-margin)//square + (y-margin)//square) % 2 == 0
            rows.extend(bytes([0 if black else 255])*3)
    def chunk(name, value):
        return struct.pack('!I', len(value)) + name + value + struct.pack('!I', zlib.crc32(name + value))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('!2I5B', width, height, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def main():
    checks = []
    def run(*args, code=0, env=None):
        result = subprocess.run(['bash', str(ROOT/'scripts/capture-board.sh'), *map(str,args)],
                                capture_output=True, text=True, timeout=20, env=env)
        assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
        return result
    with tempfile.TemporaryDirectory(prefix='portal-capture-test-') as temporary:
        folder = Path(temporary)
        target, blank = folder/'board.png', folder/'blank.png'
        png(target, True)
        png(blank, False)
        run('--check-image', target)
        run('--check-image', blank, code=1)
        checks.append('known 9x6 board accepted; blank rejected without a camera')
        output = folder/'invalid'
        for option, value in (('--width','0'), ('--height','8193'), ('--count','5'),
                              ('--fps','nan'), ('--timeout-s','0'), ('--interval-s','2x')):
            run(option, value, '--device', folder/'no-device', '--output', output, code=1)
            assert not output.exists()
        checks.append('invalid acquisition arguments rejected before creating output or opening device')
        run('--probe', '--check-image', target, code=1)
        run('--probe', code=1)
        checks.append('probe rejects offline-image mode and requires a new output directory')
        for flags in (('--snapshot', '--probe'), ('--snapshot', '--preview'),
                      ('--preview', '--probe')):
            run(*flags, '--output', output, code=1)
            assert not output.exists()
        run('--snapshot', '--check-image', target, code=1)
        run('--preview', '--check-image', target, code=1)
        if sys.platform != 'darwin':  # macOS: the preview is a Cocoa window, no DISPLAY to check
            headless = dict(os.environ, DISPLAY='', WAYLAND_DISPLAY='')
            result = run('--preview', '--output', output, '--device', folder/'no-device', code=1, env=headless)
            assert 'requires an Ubuntu desktop display' in result.stderr and not output.exists()
        checks.append('diagnostic mode conflicts and missing display rejected before camera/output access; no GUI opened')
        existing = folder/'existing'
        existing.mkdir()
        sentinel = existing/'keep.txt'
        sentinel.write_text('preserve existing photos')
        result = run('--output', existing, '--device', folder/'no-device', code=1)
        assert 'already exists' in result.stderr and sentinel.read_text() == 'preserve existing photos'
        result = run('--probe', '--output', existing, '--device', folder/'no-device', code=1)
        assert 'already exists' in result.stderr and sentinel.read_text() == 'preserve existing photos'
        assert sorted(p.name for p in existing.iterdir()) == ['keep.txt']
        checks.append('existing photo directory preserved in both board and probe modes')
        failed = folder/'failed'
        run('--device', folder/'no-device', '--output', failed, code=1)
        session = json.loads((failed/'session.json').read_text())
        assert session['result'] == 'fail' and session['calibrated'] == 0 and session['saved_images'] == 0
        assert failed.stat().st_mode & 0o077 == 0
        assert (failed/'session.json').stat().st_mode & 0o077 == 0
        checks.append('nonexistent-device failure retained as private uncalibrated metadata')
        probe = folder/'probe'
        result = run('--probe', '--timeout-s', '0.1', '--device', folder/'no-device', '--output', probe, code=1)
        session = json.loads((probe/'session.json').read_text())
        assert 'cannot open camera' in result.stderr
        assert session['scope'] == 'uncalibrated_camera_probe' and session['probe_only'] == 1
        assert session['result'] == 'fail' and session['calibrated'] == 0
        assert session['requested_images'] == session['saved_images'] == session['decoded_frames'] == 0
        assert session['observed_decoded_hz'] == session['observed_dequeued_hz'] == 0
        assert sorted(p.name for p in probe.iterdir()) == ['session.json']
        assert probe.stat().st_mode & 0o077 == (probe/'session.json').stat().st_mode & 0o077 == 0
        checks.append('board-free probe records a real device-open failure without photos or a calibration claim')
        snapshot = folder/'snapshot'
        run('--snapshot', '--timeout-s', '10', '--device', folder/'no-device', '--output', snapshot, code=1)
        session = json.loads((snapshot/'session.json').read_text())
        assert session['scope'] == 'uncalibrated_camera_snapshot' and session['snapshot_only'] == 1
        assert session['preview_enabled'] == 0 and session['calibrated'] == 0
        assert session['requested_images'] == 1 and session['saved_images'] == 0
        assert session['result'] == 'fail' and session['snapshot_warmup_s'] == 1
        assert sorted(p.name for p in snapshot.iterdir()) == ['session.json']
        assert snapshot.stat().st_mode & 0o077 == (snapshot/'session.json').stat().st_mode & 0o077 == 0
        checks.append('snapshot device-open failure retained without an image or false board/calibration success')
        pdf = folder/'board.pdf'
        generator = ['python3', str(ROOT/'scripts/make-calibration-board.py'), '--output', str(pdf)]
        subprocess.run(generator, check=True, capture_output=True)
        digest = hashlib.sha256(pdf.read_bytes()).digest()
        refused = subprocess.run(generator, capture_output=True)
        assert refused.returncode == 2 and hashlib.sha256(pdf.read_bytes()).digest() == digest
        checks.append('PDF generator refuses to overwrite the print target')
        if shutil.which('pdftoppm'):
            subprocess.run(['pdftoppm', '-r', '120', '-singlefile', '-png', str(pdf), str(folder/'printed')],
                           check=True, capture_output=True, timeout=20)
            run('--check-image', folder/'printed.png')
            checks.append('independent PDF rasterizer -> OpenCV finds the printed 9x6 target')
        else:
            checks.append('SKIP independent PDF rasterization: optional pdftoppm not installed')
    for check in checks:
        print('PASS '+check if not check.startswith('SKIP') else check)
    print('No actual camera opened; Ubuntu acquisition and physical printed dimensions remain untested.')


if __name__ == '__main__':
    main()
