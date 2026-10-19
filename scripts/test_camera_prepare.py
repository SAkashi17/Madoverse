#!/usr/bin/env python3
"""Exercise private approximate preparation with synthetic intrinsics; never launch a camera."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix='portal-camera-prepare-') as temporary:
        folder = Path(temporary)
        source = folder/'synthetic-camera.yml'
        source.write_text('''%YAML:1.0
schema_version: 1
calibrated: 1
image_width_px: 640
image_height_px: 480
camera_matrix: [500., 0., 320., 0., 500., 240., 0., 0., 1.]
distortion: [0., 0., 0., 0., 0.]
rms_px: 0.
''')
        original = hashlib.sha256(source.read_bytes()).hexdigest()
        common = ['bash', str(ROOT/'scripts/prepare-camera-check.sh'), '--intrinsics', str(source),
                  '--surface-id', 'front', '--screen-width-mm', '320', '--screen-height-mm', '200',
                  '--camera-above-top-mm', '10', '--camera-x-mm', '15', '--camera-depth-mm', '-2',
                  '--reference-eye-distance-m', '.7', '--assume-screen-normal']
        def run(command, code):
            result = subprocess.run(command, text=True, capture_output=True, timeout=30)
            assert result.returncode == code, (result.returncode, result.stdout, result.stderr)
            return result
        # Quote-sensitive path proves that generated launch syntax preserves static arguments.
        output = folder/"prepared space ' dollar$ and `tick`"
        run(common+['--output', str(output)], 0)
        layout = json.loads((output/'screens.json').read_text())
        report = json.loads((output/'preparation.json').read_text())
        assert report['result'] == 'prepared' and report['calibration_status'] == 'approximate'
        assert report['camera_opened'] is False and report['personal_scale_measured'] is False
        assert report['camera_position_inputs_m'] == [.015, .11, -.002]
        assert layout['calibration_status'] == 'approximate' and layout['surfaces'][0]['id'] == 'front'
        panel = layout['surfaces'][0]
        assert panel['bottom_left_m'] == [-.16,-.1,0] and panel['top_left_m'] == [-.16,.1,0]
        assert (panel['output_width_px'],panel['output_height_px']) == (960,600)
        assert layout['reference_eye_world_m'] == [0,0,.7]
        assert 'calibration=approximate surfaces=1' in (output/'prepare.log').read_text()
        assert 'approximate: 1' in (output/'tracking.yml').read_text()
        assert 'personal_scale_measured: 0' in (output/'viewer.yml').read_text()
        assert output.stat().st_mode & 0o077 == 0
        assert all(p.stat().st_mode & 0o077 == 0 for p in output.iterdir())
        assert hashlib.sha256(source.read_bytes()).hexdigest() == original
        # bash -n was run by preparation; inspect launch only, never execute it.
        launch = (output/'launch.sh').read_text()
        assert 'mktemp -d' in launch and '--mode camera' in launch and '--record "$PORTAL_CAMERA_RUN/eye.csv"' in launch
        print('PASS synthetic screen geometry, coordinate units, private permissions, preserved intrinsics and approximate propagation')
        before = {p.name: p.read_bytes() for p in output.iterdir()}
        run(common+['--output', str(output)], 2)
        assert before == {p.name:p.read_bytes() for p in output.iterdir()}
        print('PASS existing preparation preserved byte for byte')
        for flag, value in (('--screen-width-mm','0'), ('--screen-height-mm','nan'),
                            ('--camera-x-mm','inf'), ('--camera-above-top-mm','-1')):
            args = list(common)
            args[args.index(flag)+1] = value
            invalid = folder/'invalid'
            run(args+['--output', str(invalid)], 2)
            assert not invalid.exists()
        args = list(common);args.remove('--assume-screen-normal')
        run(args+['--output', str(folder/'unacknowledged')], 2)
        assert not (folder/'unacknowledged').exists()
        args = list(common);index=args.index('--camera-depth-mm');del args[index:index+2]
        run(args+['--output', str(folder/'no-depth')], 2)
        assert not (folder/'no-depth').exists()
        print('PASS missing and invalid inputs refused without implicit position or orientation')
        args = list(common);args[args.index('--screen-height-mm')+1]='200.3'
        odd = folder/'odd-height'
        run(args+['--output', str(odd)], 0)
        result = json.loads((odd/'screens.json').read_text())
        assert result['surfaces'][0]['output_height_px'] == 601
        assert result['quality']['total_internal_pixel_budget'] == 480*301
        assert 'internal_pixels=144480' in (odd/'prepare.log').read_text()
        print('PASS rounded output dimensions and internal pixel budget match renderer configuration')
        invalid_camera=folder/'invalid-camera.yml'
        invalid_camera.write_text('%YAML:1.0\nschema_version: 1\ncalibrated: 0\n')
        args=list(common);args[args.index('--intrinsics')+1]=str(invalid_camera)
        failed=folder/'failed'
        run(args+['--output',str(failed)],1)
        assert json.loads((failed/'preparation.json').read_text())['result']=='fail'
        assert not (failed/'launch.sh').exists() and not (failed/'tracking.yml').exists()
        print('PASS invalid intrinsics produce failure metadata and no runnable setup')
    print('No camera, model, GUI, GL rendering or HTTP server opened; no physical acceptance performed.')


if __name__ == '__main__':
    main()
